# RTL8821CE resources

`rtw8821c_fw.bin` is the unmodified Realtek 24.11 firmware from
`linux-firmware/rtw88/rtw8821c_fw.bin` (Fedora `realtek-firmware-20260410-1.fc42`,
unpacked from XZ). See `firmware.txt`. The module verifies its length and
SHA-256 before starting DMA:

```
2ef409bc418549fcf294061dd0cae1fc22fd9da79b60524950b25de18732f3f0
```

`tables.h` contains the MAC, BB, AGC, BTG type 2 and path A RF register
pairs from [Realtek rtw88 in Linux v6.12](https://github.com/torvalds/linux/tree/v6.12/drivers/net/wireless/realtek/rtw88),
`rtw8821c_table.c`, reformatted into `struct reg_pair` arrays. The PCI and
radio sequences reference `pci.c`, `mac.c`, `efuse.c`, `phy.c`, `fw.c`,
`rtw8821c.c` and their register definitions. Used under the BSD-3-Clause
option of the dual license. See `rtw88.txt`. Both notices ship in
`/system/docs/rtl8821ce/` with modular builds.
