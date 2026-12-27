#ifndef CIEL_ATA_H
#define CIEL_ATA_H

#define ATA_MAX_DEVICES 4

#define ATA_PRIMARY_IO       0x1F0
#define ATA_PRIMARY_CONTROL  0x3F6
#define ATA_SECONDARY_IO     0x170
#define ATA_SECONDARY_CONTROL 0x376

#define ATA_REG_DATA         0
#define ATA_REG_ERROR        1
#define ATA_REG_FEATURES     1
#define ATA_REG_SECTOR_COUNT 2
#define ATA_REG_LBA0         3
#define ATA_REG_LBA1         4
#define ATA_REG_LBA2         5
#define ATA_REG_DRIVE        6
#define ATA_REG_STATUS       7
#define ATA_REG_COMMAND      7

#define ATA_CMD_READ_PIO     0x20
#define ATA_CMD_WRITE_PIO    0x30
#define ATA_CMD_READ_MULTIPLE 0xC4
#define ATA_CMD_SET_MULTIPLE  0xC6
#define ATA_CMD_CACHE_FLUSH  0xE7
#define ATA_CMD_IDENTIFY     0xEC

#define ATA_STATUS_ERR       0x01
#define ATA_STATUS_DRQ       0x08
#define ATA_STATUS_SRV       0x10
#define ATA_STATUS_DF        0x20
#define ATA_STATUS_RDY       0x40
#define ATA_STATUS_BSY       0x80

#define ATA_TIMEOUT          1000000u

#endif
