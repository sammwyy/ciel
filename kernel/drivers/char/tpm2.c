/* TPM 2.0 PC Client FIFO and CRB interfaces, locality zero. Only the BSP submits
 * commands; ring 3 cannot send raw requests or choose TPM handles. */
#include <arch/platform.h>
#include <ciel/core/digest.h>
#include <ciel/device/tpm.h>
#include <ciel/lib/string.h>
#include <uapi/ciel/errors.h>
#include "tpm_internal.h"

enum { ACCESS = 0, STATUS = 0x18, FIFO = 0x24, ID = 0xf00 };
enum { VALID = 0x80, READY = 0x40, START = 0x20, DATA = 0x10, EXPECT = 8 };
static volatile uint8_t *const regs = (volatile uint8_t *)0xfed40000u;
static bool present, crb;

static bool wait_bits(unsigned reg, unsigned mask, unsigned expected)
{
    /* Syscalls may run with IRQs masked; never rely on tick advancement. */
    for (unsigned i = 0; i < 200000; i++) {
        if ((regs[reg] & mask) == expected)
            return true;
        __asm__ volatile("pause");
    }
    return false;
}

static unsigned burst(void)
{
    for (unsigned i = 0; i < 4096; i++) {
        unsigned n = regs[STATUS+1] | regs[STATUS+2] << 8;
        if (n)
            return n;
    }
    return 0;
}

enum { LOC_CTRL = 8, INTF_ID = 0x30, CTRL_REQ = 0x40, CTRL_STS = 0x44,
       CTRL_CANCEL = 0x48, CTRL_START = 0x4c, CMD_SIZE = 0x58, CMD_ADDR = 0x5c,
       RSP_SIZE = 0x64, RSP_ADDR = 0x68, DATA_BUFFER = 0x80 };

static volatile uint32_t *reg32(unsigned offset)
{
    return (volatile uint32_t *)(regs + offset);
}

static bool crb_buffer(unsigned addr, unsigned size)
{
    return *reg32(addr + 4) == 0 && *reg32(addr) == 0xfed40000u + DATA_BUFFER &&
           *reg32(size) >= sizeof(packet_t) && *reg32(size) <= 4096 - DATA_BUFFER;
}

static int crb_submit(packet_t *packet, unsigned length)
{
    *reg32(LOC_CTRL) = 1;
    if (!wait_bits(ACCESS, 0x9e, 0x82))
        return CIEL_ERR_BUSY;
    int status = CIEL_ERR_IO;
    if (*reg32(CTRL_START) & 1)
        goto release;
    *reg32(CTRL_REQ) = 1;
    if (!wait_bits(CTRL_REQ, 1, 0) || (*reg32(CTRL_STS) & 3) ||
        !crb_buffer(CMD_ADDR, CMD_SIZE) || !crb_buffer(RSP_ADDR, RSP_SIZE))
        goto release;
    for (unsigned i = 0; i < length; i++)
        regs[DATA_BUFFER + i] = packet->bytes[i];
    *reg32(CTRL_START) = 1;
    if (!wait_bits(CTRL_START, 1, 0)) {
        *reg32(CTRL_CANCEL) = 1;
        bool stopped = wait_bits(CTRL_START, 1, 0);
        *reg32(CTRL_CANCEL) = 0;
        if (!stopped) {
            present = false;
            return CIEL_ERR_TIMEOUT;
        }
        goto clear;
    }
    if (*reg32(CTRL_STS) & 1)
        goto clear;
    for (unsigned i = 0; i < 10; i++)
        packet->bytes[i] = regs[DATA_BUFFER + i];
    unsigned size = value(packet->bytes + 2);
    if (size >= 10 && size <= sizeof(*packet)) {
        for (unsigned i = 10; i < size; i++)
            packet->bytes[i] = regs[DATA_BUFFER + i];
        status = size;
    }
clear:
    /* The command and response share the window, including authorization. */
    for (unsigned i = 0; i < sizeof(*packet); i++)
        regs[DATA_BUFFER + i] = 0;
    *reg32(CTRL_REQ) = 2;
    if (!wait_bits(CTRL_REQ, 2, 0))
        status = CIEL_ERR_IO;
release:
    *reg32(LOC_CTRL) = 2;
    return status;
}

static int fifo_submit(packet_t *packet, unsigned length)
{
    uint8_t *b = packet->bytes;
    regs[ACCESS] = 2;
    if (!wait_bits(ACCESS, 0xa0, 0xa0))
        return CIEL_ERR_BUSY;
    int status = CIEL_ERR_IO;
    regs[STATUS] = READY;
    if (!wait_bits(STATUS, READY, READY))
        goto done;
    for (unsigned i = 0; i < length;) {
        unsigned n = burst();
        if (!n)
            goto done;
        while (n-- && i < length)
            regs[FIFO] = b[i++];
        if (!wait_bits(STATUS, VALID | EXPECT, VALID | (i < length ? EXPECT : 0)))
            goto done;
    }
    regs[STATUS] = START;
    if (!wait_bits(STATUS, VALID | DATA, VALID | DATA))
        goto done;
    unsigned size = 10;
    for (unsigned i = 0; i < size;) {
        unsigned n = burst();
        if (!n || !(regs[STATUS] & DATA))
            goto done;
        while (n-- && i < size)
            b[i++] = regs[FIFO];
        if (i == 10) {
            size = value(b+2);
            if (size < 10 || size > sizeof(packet->bytes))
                goto done;
        }
    }
    if (!wait_bits(STATUS, VALID | DATA, VALID))
        goto done;
    status = (int)size;
done:
    regs[STATUS] = READY;
    regs[ACCESS] = 0x20;
    return status;
}

int tpm_submit(packet_t *packet, unsigned length, unsigned code)
{
    if (!present)
        return CIEL_ERR_UNSUPPORTED;
    if (length < 10 || length > sizeof(*packet))
        return CIEL_ERR_INVALID;
    uint8_t *b = packet->bytes;
    unsigned tag = code == CREATE_PRIMARY || code == LOAD || code == CREATE || code == UNSEAL ?
                   0x8002 : 0x8001;
    put16(b, tag);
    put32(b+2, length);
    put32(b+6, code);
    int result = crb ? crb_submit(packet, length) : fifo_submit(packet, length);
    if (result < 0)
        return result;
    if (value(b+6))
        return code == UNSEAL ? CIEL_ERR_ACCESS : CIEL_ERR_IO;
    return word(b) == tag ? result : CIEL_ERR_IO;
}

void tpm_init(unsigned method)
{
    if (method == 7) {
        if ((*reg32(INTF_ID) & 15) == 1) {
            present = crb = true;
            klog("[tpm ] TPM 2.0 CRB available\n");
        }
        return;
    }
    if (method != 6)
        return;
    if (regs[ID] == 0xff && regs[ID+1] == 0xff)
        return;
    present = true;
    klog("[tpm ] TPM 2.0 FIFO available\n");
}

int tpm_entropy(uint8_t seed[32])
{
    packet_t packet;
    unsigned done = 0;
    int result = CIEL_ERR_IO;
    for (unsigned i = 0; i < 8 && done < 32; i++) {
        put16(packet.bytes+10, 32-done);
        int size = tpm_submit(&packet, 12, GET_RANDOM);
        if (size < 0) {
            result = size;
            break;
        }
        if (size <= 12 || word(packet.bytes+10) != (unsigned)size-12 ||
            (unsigned)size-12 > 32-done)
            break;
        memcpy(seed+done, packet.bytes+12, size-12);
        done += size-12;
    }
    secret_clear(&packet, sizeof(packet));
    return done == 32 ? 0 : result;
}

static unsigned session(uint8_t *b, unsigned handle, const uint8_t *auth)
{
    put32(b+10, handle);
    put32(b+14, auth ? 41 : 9);
    put32(b+18, 0x40000009); /* TPM_RS_PW */
    put16(b+22, 0);
    b[24] = 0;
    put16(b+25, auth ? 32 : 0);
    if (auth)
        memcpy(b+27, auth, 32);
    return auth ? 59 : 27;
}

static int handle(packet_t *p, unsigned size, unsigned code, unsigned *out)
{
    int n = tpm_submit(p, size, code);
    if (n < 0)
        return n;
    if (n < 18 || p->bytes[10] != 0x80)
        return CIEL_ERR_IO;
    *out = value(p->bytes+10);
    return 0;
}

void tpm_release(packet_t *p, unsigned object)
{
    if (object) {
        put32(p->bytes+10, object);
        tpm_submit(p, 14, FLUSH);
    }
}

/* Recreate a restricted ECC storage parent in the owner hierarchy.
 * No TPM NV writes, ownership changes or persistent handle allocations. */
static int primary(packet_t *p, unsigned *out)
{
    static const uint8_t parameters[] = {
        0,4, 0,0, 0,0,                         /* empty sensitive */
        0,26, 0,0x23, 0,11, 0,3,0,0x72, 0,0,  /* ECC, SHA-256, restricted storage */
        0,6, 0,128, 0,0x43, 0,16, 0,3, 0,16,  /* AES-128-CFB, P-256, null KDF */
        0,0, 0,0, 0,0, 0,0,0,0                /* unique, outsideInfo, PCRs */
    };
    unsigned at = session(p->bytes, 0x40000001, NULL);
    memcpy(p->bytes+at, parameters, sizeof(parameters));
    return handle(p, at+sizeof(parameters), CREATE_PRIMARY, out);
}

/* Keyed hash with NULL scheme, fixedTPM, fixedParent, userWithAuth,
 * noDA. Authorization must be an independent high-entropy 32-byte secret. */
static const uint8_t sealed_template[] = {0,8, 0,11, 0,0,4,0x52, 0,0, 0,16};

static unsigned public_area(uint8_t *out, const uint8_t *policy)
{
    memcpy(out, sealed_template, sizeof(sealed_template));
    if (!policy)
        return sizeof(sealed_template);
    out[7] &= ~0x40; /* No password-only alternative to the PCR policy. */
    put16(out+8, 32);
    memcpy(out+10, policy, 32);
    put16(out+42, 16);
    return 44;
}

static unsigned object_size(const uint8_t *b, unsigned max, const uint8_t *policy)
{
    if (max < 2)
        return 0;
    uint8_t prefix[44];
    unsigned len = public_area(prefix, policy);
    unsigned priv = word(b)+2;
    if (priv <= 2 || priv+len+36 > max || word(b+priv) != len+34 ||
        memcmp(b+priv+2, prefix, len) || word(b+priv+2+len) != 32)
        return 0;
    return priv+len+36;
}

static void object_name(uint8_t name[34], const uint8_t *public)
{
    put16(name, 11);
    sha256(public+2, word(public), name+2);
}

/* CreatePrimary response starts with handle, parameterSize, then outPublic.
 * Only accept the P-256 storage template and full-size coordinates. */
static bool parent_info(const packet_t *packet, uint8_t name[34], uint8_t point[65])
{
    const uint8_t *b = packet->bytes, *pub = b+18;
    if (value(b+2) < 110 || value(b+14) < 92 || value(b+14) > value(b+2)-18 ||
        word(pub) != 90 || word(pub+2) != 0x23 || word(pub+4) != 11 ||
        word(pub+10) || word(pub+20) != 3 || word(pub+24) != 32 || word(pub+58) != 32)
        return false;
    object_name(name, pub);
    point[0] = 4;
    memcpy(point+1, pub+26, 32);
    memcpy(point+33, pub+60, 32);
    return true;
}

int tpm_protect(bool seal, const uint8_t auth[32], uint8_t key[32], ciel_sealed_key_t *blob,
                unsigned pcrs)
{
    if (!present)
        return CIEL_ERR_UNSUPPORTED;
    packet_t packet;
    tpm_session_t s = {0};
    uint8_t name[34], point[65], digest[32];
    const uint8_t *policy = pcrs ? digest : NULL;
    uint8_t *b = packet.bytes;
    unsigned parent = 0, object = 0;
    int result = primary(&packet, &parent);
    if (result)
        goto done;
    if (pcrs) {
        result = CIEL_ERR_IO;
        if (!parent_info(&packet, name, point))
            goto done;
        result = tpm_start(&packet, parent, point, true, &s);
        if (result)
            goto done;
        result = tpm_policy(&packet, s.handle, pcrs, digest);
        if (result)
            goto done;
        if (seal) {
            tpm_release(&packet, s.handle);
            secret_clear(&s, sizeof(s));
            result = tpm_start(&packet, parent, point, false, &s);
            if (result)
                goto done;
        }
    }
    if (seal) {
        unsigned at = pcrs ? SESSION_PARAMS : session(b, parent, NULL);
        put16(b+at, 68);
        put16(b+at+2, 32);
        memcpy(b+at+4, auth, 32);
        put16(b+at+36, 32);
        memcpy(b+at+38, key, 32);
        unsigned len = public_area(b+at+72, policy);
        put16(b+at+70, len+2);
        memset(b+at+72+len, 0, 8);
        int n = pcrs ? tpm_authorized(&packet, &s, CREATE, parent, name, NULL, 80+len) :
                       tpm_submit(&packet, at+80+len, CREATE);
        result = n < 0 ? n : CIEL_ERR_IO;
        if (n < 14 || value(b+10) > (unsigned)n-14)
            goto done;
        unsigned size = object_size(b+14, value(b+10), policy);
        if (!size || size > sizeof(*blob))
            goto done;
        memset(blob, 0, sizeof(*blob));
        memcpy(blob->bytes, b+14, size);
        result = 0;
    } else {
        unsigned size = object_size(blob->bytes, sizeof(*blob), policy);
        if (!size) {
            result = pcrs ? CIEL_ERR_ACCESS : CIEL_ERR_INVALID;
            goto done;
        }
        unsigned at = session(b, parent, NULL);
        memcpy(b+at, blob->bytes, size);
        result = handle(&packet, at+size, LOAD, &object);
        if (result)
            goto done;
        int n;
        if (pcrs) {
            object_name(name, blob->bytes+2+word(blob->bytes));
            n = tpm_authorized(&packet, &s, UNSEAL, object, name, auth, 0);
        } else {
            at = session(b, object, auth);
            n = tpm_submit(&packet, at, UNSEAL);
        }
        result = n < 0 ? n : CIEL_ERR_IO;
        if (n >= 48 && value(b+10) == 34 && word(b+14) == 32) {
            memcpy(key, b+16, 32);
            result = 0;
        }
    }
done:
    tpm_release(&packet, s.handle);
    tpm_release(&packet, object);
    tpm_release(&packet, parent);
    secret_clear(&s, sizeof(s));
    secret_clear(&packet, sizeof(packet));
    return result;
}
