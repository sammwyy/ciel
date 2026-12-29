/*
 * USB Mass Storage Bulk-Only Transport and SCSI READ/WRITE(10,16).
 *
 * USB host controllers are transport providers. This layer deliberately knows
 * nothing about UHCI, EHCI, XHCI, addresses, endpoints, or enumeration; it
 * converts the standardized bulk protocol into a block_device_t.
 */

#include <ciel/kernel.h>
#include <ciel/lib/printf.h>
#include <ciel/lib/string.h>
#include <ciel/sched/sync.h>
#include "usb_msc.h"

#define MSC_CBW_SIGNATURE 0x43425355u
#define MSC_CSW_SIGNATURE 0x53425355u
#define MSC_CBW_LENGTH    31
#define MSC_CSW_LENGTH    13
#define MSC_MAX_TRANSFER  64
#define MSC_MAX_ATTEMPTS  4

#define SCSI_TEST_UNIT_READY 0x00
#define SCSI_INQUIRY         0x12
#define SCSI_READ_CAPACITY   0x25
#define SCSI_READ10          0x28
#define SCSI_WRITE10         0x2A
#define SCSI_SYNC_CACHE      0x35
#define SCSI_READ16          0x88
#define SCSI_WRITE16         0x8A
#define SCSI_CAPACITY16      0x9E

typedef struct PACKED {
    uint32_t signature;
    uint32_t tag;
    uint32_t transfer_length;
    uint8_t  flags;
    uint8_t  lun;
    uint8_t  command_length;
    uint8_t  command[16];
} msc_cbw_t;

typedef struct PACKED {
    uint32_t signature;
    uint32_t tag;
    uint32_t residue;
    uint8_t  status;
} msc_csw_t;

/* Bulk transfers occasionally stall or time out on real controllers under
 * load; a single glitch used to surface as a hard failure (e.g. a decoder
 * giving up on a file mid-read). Retry the whole command a few times,
 * resetting the device between attempts, before reporting failure. */
static bool transfer(usb_msc_transport_t *msc, uint8_t command, uint64_t lba,
                     void *data, uint32_t length, bool write)
{
    bool locked = thread_current() != NULL;
    if (locked)
        kmutex_lock(&msc->lock);
    bool result = false;
    for (int attempt = 0; attempt < MSC_MAX_ATTEMPTS && !result; attempt++) {
        msc_cbw_t cbw;
        memset(&cbw, 0, sizeof(cbw));
        cbw.signature = MSC_CBW_SIGNATURE;
        cbw.tag = ++msc->tag;
        cbw.transfer_length = length;
        cbw.flags = write ? 0 : 0x80;
        cbw.lun = msc->lun;
        bool wide = command == SCSI_CAPACITY16 || command == SCSI_READ16 || command == SCSI_WRITE16;
        cbw.command_length = wide ? 16 : command == SCSI_TEST_UNIT_READY ? 6 : 10;
        cbw.command[0] = command;
        if (command == SCSI_CAPACITY16) {
            cbw.command[1] = 0x10;
            cbw.command[13] = length;
        } else if (length && command != SCSI_READ_CAPACITY) {
            unsigned bytes = wide ? 8 : 4;
            for (unsigned i = 0; i < bytes; i++)
                cbw.command[1 + bytes - i] = lba >> (8 * i);
            cbw.command[wide ? 13 : 8] = length / msc->block_size;
        }

        bool ok = msc->bulk_out(msc->context, &cbw, MSC_CBW_LENGTH);
        if (ok && length && data) {
            usb_msc_bulk_fn transfer_fn = write ? msc->bulk_out : msc->bulk_in;
            ok = transfer_fn(msc->context, data, length);
        }
        if (ok) {
            msc_csw_t csw;
            memset(&csw, 0, sizeof(csw));
            ok = msc->bulk_in(msc->context, &csw, MSC_CSW_LENGTH);
            if (ok && csw.signature == MSC_CSW_SIGNATURE && csw.tag == cbw.tag &&
                csw.residue <= length) {
                if (csw.status == 1)
                    continue; /* SCSI command failed; transport is synchronized. */
                result = csw.status == 0 && !csw.residue;
            }
        }
        if (!result && (!msc->reset || !msc->reset(msc->context)))
            break;
    }
    if (locked)
        kmutex_unlock(&msc->lock);
    return result;
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static bool msc_read(block_device_t *device, uint64_t lba, void *buffer,
                     uint32_t sectors)
{
    usb_msc_transport_t *msc = device ? device->private_data : NULL;
    if (!msc || !buffer || lba + sectors > device->sector_count ||
        lba + sectors < lba || sectors > MSC_MAX_TRANSFER)
        return false;
    return transfer(msc, lba + sectors > (1ULL << 32) ? SCSI_READ16 : SCSI_READ10, lba, buffer,
                    sectors * device->sector_size, false);
}

static bool msc_write(block_device_t *device, uint64_t lba, const void *buffer,
                      uint32_t sectors)
{
    usb_msc_transport_t *msc = device ? device->private_data : NULL;
    if (!msc || !buffer || lba + sectors > device->sector_count ||
        lba + sectors < lba || sectors > MSC_MAX_TRANSFER)
        return false;
    return transfer(msc, lba + sectors > (1ULL << 32) ? SCSI_WRITE16 : SCSI_WRITE10, lba, (void *)buffer,
                    sectors * device->sector_size, true);
}

static bool msc_flush(block_device_t *device)
{
    return transfer(device->private_data, SCSI_SYNC_CACHE, 0, NULL, 0, true);
}

bool usb_msc_init(block_device_t *device, usb_msc_transport_t *transport,
                  const char *name)
{
    if (!device || !transport || !transport->bulk_in ||
        !transport->bulk_out || (transport->block_size != 512 &&
        transport->block_size != 2048 && transport->block_size != 4096) ||
        transport->block_count == 0)
        return false;
    kmutex_init(&transport->lock);
    *device = (block_device_t){.sector_count = transport->block_count,
        .sector_size = transport->block_size, .private_data = transport, .read = msc_read,
        .read_only = transport->block_size == 2048};
    if (!device->read_only) {
        device->write = msc_write;
        device->flush = msc_flush;
    }
    ksnprintf(device->name, sizeof(device->name), "%s", name ? name : "usb0");
    return true;
}

bool usb_msc_probe(block_device_t *device, usb_msc_transport_t *transport,
                   const char *name)
{
    if (!transport || !device || !transport->bulk_in ||
        !transport->bulk_out || transport->block_size == 0)
        return false;

    kmutex_init(&transport->lock);
    if (!transfer(transport, SCSI_TEST_UNIT_READY, 0, NULL, 0, false))
        return false;

    uint8_t capacity[32];
    if (!transfer(transport, SCSI_READ_CAPACITY, 0, capacity, 8, false))
        return false;
    uint64_t last_lba = be32(capacity);
    uint32_t block_size = be32(capacity + 4);
    if (last_lba == UINT32_MAX) {
        if (!transfer(transport, SCSI_CAPACITY16, 0, capacity, sizeof(capacity), false))
            return false;
        last_lba = (uint64_t)be32(capacity) << 32 | be32(capacity + 4);
        block_size = be32(capacity + 8);
        if (!block_size || last_lba >= ~(uint64_t)0 / block_size)
            return false;
    }
    transport->block_size = block_size;
    transport->block_count = last_lba + 1;
    return usb_msc_init(device, transport, name);
}
