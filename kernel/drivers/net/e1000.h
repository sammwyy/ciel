#ifndef CIEL_E1000_H
#define CIEL_E1000_H

#include <ciel/net/ethernet.h>

#define E1000_VENDOR 0x8086
#define E1000_DEVICE 0x100e
#define E1000_82545EM 0x100f
#define RX_COUNT 32
#define TX_COUNT 32
#define BUFFER_SIZE 2048

#define REG_CTRL  0x0000
#define REG_STATUS 0x0008
#define REG_EERD  0x0014
#define REG_IMC   0x00D8
#define REG_RCTL  0x0100
#define REG_TCTL  0x0400
#define REG_TIPG  0x0410
#define REG_RAL   0x5400
#define REG_RAH   0x5404
#define REG_RDBAL 0x2800
#define REG_RDBAH 0x2804
#define REG_RDLEN 0x2808
#define REG_RDH   0x2810
#define REG_RDT   0x2818
#define REG_TDBAL 0x3800
#define REG_TDBAH 0x3804
#define REG_TDLEN 0x3808
#define REG_TDH   0x3810
#define REG_TDT   0x3818

#define CTRL_RST  0x04000000u
#define CTRL_SLU  0x00000040u
#define RCTL_EN   0x00000002u
#define RCTL_SBP  0x00000004u
#define RCTL_UPE  0x00000008u
#define RCTL_MPE  0x00000010u
#define RCTL_BAM  0x00008000u
#define RCTL_BSIZE_2048 0
#define RCTL_SECRC 0x04000000u
#define TCTL_EN   0x00000002u
#define TCTL_PSP  0x00000008u
#define TX_CMD_EOP 0x01
#define TX_CMD_IFCS 0x02
#define TX_CMD_RS 0x08
#define TX_STATUS_DD 0x01

#endif
