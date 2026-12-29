# x86 BIOS hardware catalog

This is a **device** matrix, not certification of a motherboard. The release
uses `-march=i586`, CPUID, x87 and PSE. Optional CPU paths and the required
state saves are described in [CPU and platform](hardware.md#cpu-and-platform).
The boot CD still needs a BIOS that reads El Torito media. A controller
must be visible to a built-in driver to host the system volume after handoff.

**Evidence:** Q = QEMU 9.2.4 guest, H = host model, A = synthetic firmware
in a QEMU guest, V = earlier VirtualBox result, U = not exercised on that
device. No physical Ciel runs. A match, even with a revision, is not a
successful probe. IDs, classes and revisions are hexadecimal. `base`
means retained from `ce227f7`, not newly implemented in this series.

## Release measurements

GCC 15.2.1, GNU ld 2.44, release drivers through `de24527`. Kernel `size`:
608125 text + 640 data + 252052 BSS = 860817 B. Flat kernel 610944 B;
BIOS stage 4096 B. Production/test ISO: 5771264/8407040 B. The production
list has 32 modules (355268 B before ISO padding) and a 3636 B CDI2 directory
with 72 match slots and four dependency edges. Limits remain 128 modules,
4096 match slots and 1024 dependencies.
`E1000=builtin` is a different selection, not the sum of every module:
620341 + 896 + 252820 = 874057 B, ISO 5218304 B. No CDI2, `.ko`, Wi-Fi
firmware or module loader in that variant.

Release SHA-256, compared with clean builds in different staging paths:

```text
028f8094b3741edfea1bebcf37534fc6d7aa1b43f4553423dd8908fd3c09420b  ciel.elf
0b210bd68f1f0f5706591208bf8c3262003e11f1a2d38606cd7c429e7aee5fd1  ciel.iso
```

Run these from the repository root. Use a single QMP client on port 4455.
The measurement script uses the production CD, TCG, no writable disk, text
or the 800x600 VBE menu entry, and checks the complete loaded module set,
CPU count, desktop or console readiness and DHCP when a NIC is present.

```sh
make -j16
make -j16 build/ciel-test.iso
make -j16 verify-reproducible
sha256sum build/ciel.elf build/ciel.iso
make -j16 E1000=builtin
size build/ciel.elf
python3 tools/driver_sizes.py build
python3 tests/qemu/hardware_memory.py build/ciel.iso --catalog
make test
make -j16 storage-test
make check
python3 tests/qemu/qemu_test.py --iso build/ciel.iso --mem 8
```

All RAM readings below are **KiB**. Free at shell is the first ring-3
shell spawn; desktop is immediately after initialization. Peak is the
cumulative physical frame high-water mark including reservations, not
host RSS. A dash indicates no such sample. The first four rows use the
same Pentium, standard VGA and IDE CD. Before this series the 8 MiB
pre-graphics values were 5928 and 5380, respectively: **+8 and +132**
free. The final NIC + audio cost is 424 KiB, not the disk size of two ELFs.

| RAM / CPU | Added devices | Initial free | Before graphics | Shell / desktop free | Desktop peak |
|---|---|---:|---:|---:|---:|
| 4 MiB Pentium | none | 1840 | - | 1784 | - |
| 4 MiB Pentium | 82540EM + AC97 | 1840 | - | 1360 | - |
| 8 MiB Pentium | none | 5936 | 5936 | 4060 | 3616 |
| 8 MiB Pentium | 82540EM + AC97 | 5936 | 5512 | 3636 | 4040 |
| 4 MiB Pentium | ACPI off, APM; different E820 map | 1968 | - | 1896 | - |
| 8 MiB Pentium II | 82557B + UHCI | 5936 | 5876 | 4000 | 3676 |
| 8 MiB Pentium III | 82558A + OHCI | 5936 | 5892 | 4016 | 3660 |
| 8 MiB Athlon | RTL8139 + ES1370 | 5932 | 5596 | 3720 | 3956 |
| 8 MiB Opteron G1 | 82544GC + ICH6 HDA + EHCI | 5932 | 5460 | 3584 | 4092 |
| 8 MiB Phenom | 82574L + ICH9 HDA | 5932 | 5476 | 3600 | 4076 |
| 8 MiB Core 2 Duo, 2 CPUs | PCnet, SVGA II, laptop SSDT | 5932 | 5668 | 3792 | 3884 |
| 8 MiB Core Duo, 1 CPU | VirtIO VGA, xHCI, USB ECM | 5928 | 5852 | 3956 | 3716 |
| 8 MiB Pentium II | Rage 128 Pro, UHCI, UAC1 | 5936 | 5896 | 3756 | 3920 |
| 8 MiB Pentium III | Radeon RV100 | 5936 | 5920 | 4044 | 3632 |

These are QEMU CPU models on `pc` (440FX `8086:1237@02`, PIIX3 IDE
`8086:7010@00`), **not** emulations of the boards below. In particular
Opteron G1 is not Athlon 64, Phenom is not Phenom II, and Core Duo is
not Pentium M. No separate runs of MMX, Duron, Athlon XP/II, Pentium 4
or the mobile Pentiums. Q35 storage is tested separately.

In both reference boots with devices the first module used 152 KiB
(peak 1892) and the second 272 KiB (peak 2164). The 8 MiB free counter
went 5936 -> 5784 -> 5512. Both shared IRQ 11; raw PCI values were
`8086:100e@03` BAR0 `febc0000` and `8086:2415@01` BAR0/1 `c001/c401`.
The laptop run loaded a single interpreter (168 KiB delta), four 12 KiB
consumers and SVGA (12 KiB); peak after loading was 2008. The `usb-net`
run spent 12 KiB on each of three network preloads even without ASIX
or Realtek hardware.
UHCI without a PCI/ISA PCM backend preloads UAC1 (12 KiB resident);
the 264 KiB queue and transfer schedule are allocated on speaker bind,
after the pre-graphics sample. The ATI modules reuse the common RAM image.
The script prints all BARs, IRQs, module free deltas and cumulative peaks.
It cannot isolate a transient allocation hidden by an earlier peak.

## Built-in matrix

Image/resident columns are **bytes** of retained input sections in the
release link map, excluding alignment and debug data, with BSS added only
to resident. These are not separate disk files. DMA costs in the next
column are page-rounded; small object sizes are i386 payloads excluding
heap metadata. A shared row is charged once, not per ID.

| Family / selector | Image B | Resident B | Dynamic cost, evidence and limits | Commit |
|---|---:|---:|---|---|
| BIOS, VBE, E820, PnP, APM | 4096 | - | Q/A: 4084 B v7 record, 32 KiB bounce, up to 32 KiB PnP nodes in reserved low RAM. Kernel image compared with ELF after USB keyboard boot | `48ee9a4` `e60dfb7` |
| CPU / SMP / LAPIC | 2617 | 2641 | Q: scalar x87, SSE, AVX2 context isolation, 2 CPUs; AP stacks per online CPU | base |
| PIC / PIT / RTC / COM1 | 2443 | 2490 | Q: early diagnostics, timers, UTC, no driver DMA | base |
| PMM / paging / DMA | 5123 | 140335 | Q: page tables and 4 KiB frames on demand; ISA below 16 MiB, no 64 KiB crossing | `be6e3e3` |
| PCI + registry | 2684 | 3393 | Q: 1088 B per 16 stable slots, 256 devices, 160 drivers; late NIC behind bridges | `45bb959` |
| CDI2 module loader | 6268 | 6268 | Q/H: one index plus one temporary ELF, aligned permission groups, hash and rollback; no hot unload | `ce5de81` `501ca26` `803f3f8` |
| PnP BIOS / ISA | 1764 | 1764 | H/A: borrowed nodes and registry slots; assigned resources only, no isolation or live BAR sizing | `e60dfb7` `6506c94` |
| VGA text + DISPI `1234:1111`, `80ee:beef`, `1af4:1050`, `1b36:0100` | 4375 | 4529 | Q: shared 32-bit back buffer (1876 KiB at 800x600); no allocation for VGA text | `7a4e4c4` |
| i8042 keyboard + mouse, TrackPoint | 5072 | 8221 | Q relative, H TrackPoint ID/scroll and secondary reports; no DMA | `332e325` `3268fcc` `501ca26` |
| USB core, HID, BOT | 6245 | 7284 | Q: 4 media slots; 12 + 60 B/port per hub. One selected function; no general HID parser or UAS | `06f288f` `1ac7d47` `179c92d` `803f3f8` `de24527` |
| UHCI `0c0300`, `8086:7020@01` | 3608 | 3612 | Q: 12 KiB + 204 B, BAR4 I/O, PIIX3/4 legacy traps, direct and hub. Optional schedule counted with UAC1 | `06f288f` `1ac7d47` `803f3f8` |
| OHCI `0c0310`, `106b:003f@00` | 3113 | 3113 | Q: 8 KiB + 48 B + 60 B/port, BAR0, HCCA, 500 ms ownership wait, direct and hub | `9e3ccd3` `1ac7d47` |
| EHCI `0c0320`, `8086:24cd@10` | 2634 | 2634 | Q: 16 KiB + 28 B + 60 B/port, BAR0, high speed; companions for slow devices | `06f288f` |
| xHCI `0c0330`, `1b36:000d@01` | 4602 | 4602 | Q: 8 KiB + 480 B, 0-32 scratch pages, 12 KiB + 144 B/slot; direct ports | `06f288f` `2587bd1` `179c92d` |
| PATA/ATAPI `0101`, VT6421A `1106:3249@80`, SiI `1095:3112@01/02`, `3114@02`, nForce3 `10de:00e3,00ee@a2`, CK804 `10de:0054,0055@a3` | 4925 | 4970 | Q IDE + H mixed modes and active SATA links; 424 B/channel, PIO LBA28. No RAID, link training or mode change | `4205ed4` `a6ccf34` `4623508` |
| AHCI `010601` | 2460 | 2464 | Q ICH9: 8 KiB + 216 B/port, BAR5, one non-NCQ slot, optical changes not SATA disk hotplug | base |
| VirtIO Block `1af4:1001` | 1919 | 2187 | Q: 12-36 KiB per legacy queue including request, 3 s timeout; no modern-only device | base |
| SDHCI `080500/01` | 2263 | 2267 | Q: 212 B/slot, BAR0, PIO, 3.3 V SD v2, reinsertion | base |
| TPM2 FIFO/CRB + session | 6018 | 6020 | Q swtpm: locality zero, shared MMIO, no driver DMA | base |
| Entropy + VirtIO RNG `1af4:1005` | 1281 | 1321 | Q/H: 8-32 KiB queue, rejects stuck source, partial completions | base |
| Ethernet dispatch + Wi-Fi service | 1084 | 1209 | Q/H: shared worker and link state, one interface | `2b4c6bc` `2587bd1` |
| PCM + PC speaker | 2756 | 2882 | Q: 256 KiB only for selected PCM (counted in module table); speaker independent | `ae51ae8` `803f3f8` |
| ACPI discovery + battery/panel services + APM bridge | 3074 | 3208 | Q/A: borrowed firmware tables, no embedded AML interpreter in kernel; no APM if RSDP present | `93ca2b7` `98b89bb` |

## Module matrix

File is the ELF length; `size` is unrounded text + data + BSS. Resident is
**KiB of executable / read-only / writable pages**, including zero-fill.
The [report](../tools/driver_sizes.py) uses `readelf -SW`, honors alignment
within each group, then rounds each group once. Dynamic is **additional**
driver allocation in KiB, not total PMM change. The loader temporarily
holds the ELF too. For host-only drivers these are allocation budgets,
not measured guest peaks. Common network buffers, allocator arenas,
filesystem caches and page tables are excluded.

| Module / match | File B | `size` B | Resident KiB | Dynamic, evidence and limits | Commit |
|---|---:|---:|---|---|---|
| `e100.ko` `8086:1229,1209` | 5340 | 2401 | 4/4/4 | 20 DMA; Q 82557B@02, 82558A@04, 82559C/ER, MII, simplified RFD; H teardown | `f1a327e` `a32a2c3` `78f0c7e` |
| `3c59x.ko` `10b7:9000,9050,9055,9200@78` | 5944 | 3012 | 4/4/4 | 16 DMA; H TPO, TX, B/C-TX; EEPROM, list ownership, link and rollback, not FIFO-only Vortex | `e731215` `904fcb4` `f56a3af` `78f0c7e` |
| `e1000.ko` `8086:100e,100f,100c,101e@03` | 6040 | 3337 | 4/4/4 | 136 DMA + adapter; Q 82540EM/82545EM/82544GC, H 82540EP IBM `1014:0549` only. 32 RX + 32 TX; also built-in option | `af8eefb` `ef0ac9a` `f59d6dc` |
| `e1000e.ko` `8086:109a@00,10d3` | 6040 | 3417 | 4/4/4 | 136 DMA + adapter; H 82573L, Q 82574L@00. No managed 82573E/V. Quarantine on failed DMA drain | `af8eefb` `ef0ac9a` |
| `pcnet.ko` `1022:2000` | 4336 | 1806 | 4/4/4 | 20 DMA; Q rev 10, style 2, late link and wrap; H teardown | `2b4c6bc` `78f0c7e` |
| `realtek.ko` `10ec:8139,8168,8169` | 5192 | 2258 | 4/4/4 | 20/44 DMA; Q 8139@20, H byte ring and descriptor setup, no PHY revision scripts | `2b4c6bc` `78f0c7e` |
| `rhine.ko` `1106:3065@40,3106@95` | 4952 | 2187 | 4/4/4 | 20 DMA; H VT6102/VT6105 speed, duplex, malformed frames and rollback, not VT6105M | `e0e621c` `78f0c7e` |
| `b44.ko` `14e4:170c@02` | 5924 | 2870 | 4/4/4 | 32 DMA below 1 GiB; H BCM4401-B0 internal PHY, SPROM, CAM, recovery | `565a5d0` `78f0c7e` |
| `nforce-net.ko` `10de:00df@a2,0057@a3` | 6692 | 3410 | 4/4/4 | 24 DMA; H CK8S v2 and CK804 v3 descriptors, reversed and ordered MACs, TX timeout, removal. Full duplex only | `be632da` |
| `ac97-intel.ko` `8086:2415,2425,2445,2485,24c5,24d5,266e` | 4848 | 2005 | 4/4/4 | 260 DMA; Q 2415@01, other ICH IDs U; needs legacy I/O BAR0/1 | `ae51ae8` |
| `ac97-via.ko` `1106:3058,3059@30/50/60` | 3772 | 1504 | 4/4/4 | 292; H function 5, SGD or DXS0, stall and pause; no VT8233A | `a97d50b` |
| `es137x.ko` `1274:5000,1371` | 3536 | 1518 | 4/4/4 | 288; Q ES1370@00, H both DAC2 engines, VMware ES1371 excluded | `ae51ae8` `91d2657` |
| `hda.ko` `040300` Intel, `15ad:1977`, `1002:4383,437b`, `1022:780d` | 5000 | 2512 | 4/4/4 | 292; Q 2668@01 and 293e@03, H AMD/ATI and VMware synthetic codec. One analog route; skips HDMI | `ae51ae8` `91d2657` |
| `sb16.ko` `isa:sb16` | 3584 | 1412 | 4/4/4 | 288 (16-bit) or 304 (8-bit incl. conversion); Q both WAV, A PnP. DSP 4.x, 220h IRQ5 DMA1+5 only | `db52836` `be6e3e3` `e60dfb7` |
| `usb-audio.ko` `usb:audio` | 4924 | 2729 | 4/4/4 | 256 PCM + 8 UHCI DMA on bind; H/Q UAC1, Q `46f4:0002`, stereo WAV, unplug during drain, reconnect. Synchronous 48 kHz only | `803f3f8` |
| `synaptics.ko` `ps2:synaptics` | 3916 | 1601 | 4/4/4 | 0; H absolute packets, tap, scroll, 3-byte guest and relative fallback | `3268fcc` `332e325` |
| `alps.ko` `ps2:alps` | 3856 | 1711 | 4/4/4 | 0; H v2 `53-02-0a/14` and `22-02-14`, remote packet, tap, edge scroll and stick. No interleaved or v3+ devices | `501ca26` |
| `acpi.ko` `acpi:power` | 133308 | 99557 | 68/32/4 | AML-dependent heap; A +64 beyond pages in laptop run; one interpreter, no shared EC global lock | `93ca2b7` |
| `battery.ko` `acpi:battery` | 1832 | 1034 | 4/4/4 | shared AML; A PNP0C0A + ACPI0003, removable bay and shutdown; private PNP0C09 / SBS U | `9c9f72a` `93ca2b7` |
| `acpi-lid.ko` `acpi:lid` | 872 | 187 | 4/4/4 | shared AML; A PNP0C0D, polling only | `93ca2b7` |
| `acpi-video.ko` `acpi:video` | 1332 | 663 | 4/4/4 | shared AML; A internal `_BCL/_BQC/_BCM`, restore on reopen, external left alone | `93ca2b7` |
| `acpi-thermal.ko` `acpi:thermal` | 900 | 212 | 4/4/4 | shared AML; A `_TMP`, four zones, no fan writes | `93ca2b7` |
| `apm.ko` `apm:bios` | 1856 | 731 | 4/4/4 | 0 private DMA; Q/H APM 1.2 protected status and off request only | `98b89bb` |
| `virtio-gpu.ko` `1af4:1050` | 12460 | 7710 | 8/4/4 | 4 KiB for two queues + optional 16 cursor and 256 staging; Q standalone and VGA, fallback. VirGL not retested here | `7a4e4c4` |
| `svga.ko` `15ad:0405` | 6076 | 3062 | 4/4/4 | mapped FIFO/VRAM, shared compositor; Q mode, cursor and copies, not Workstation | `7a4e4c4` |
| `vbva.ko` `80ee:beef` | 3284 | 1410 | 4/4/4 | 64 KiB damage ring in VRAM; V prior DISPI path, U new module on VirtualBox | `7a4e4c4` |
| `rage128.ko` `1002:5046@00` | 3848 | 1941 | 4/4/4 | 0 private DMA; H/Q Rage 128 Pro PF, fill, overlap copy, H timeout. 32-bit BIOS mode only | `a14b31e` |
| `radeon.ko` `1002:5159@00` | 3864 | 1960 | 4/4/4 | 0 private DMA; H/Q RV100 QY, fill, overlap copy, H timeout. No other Radeon implied | `a14b31e` |
| `rtl8821ce.ko` `10ec:c821` | 87256 | 83937 | 28/52/8 | 108 DMA + transient 139472 B firmware; H/A station and simulated radio, U RF | `4589969` |
| `cdc-ether.ko` `usb:network` | 3824 | 2233 | 4/4/4 | uses xHCI slot; H/Q ECM class 02/06, DHCP, remove in traffic, new MAC. No RNDIS | `2587bd1` `179c92d` |
| `asix.ko` `usb:network` | 5092 | 2550 | 4/4/4 | 2 RX on bind + shared xHCI slot; H `0b95:7720` bcd 0001 AX88772A only, complementary lengths and MII | `179c92d` |
| `rtl8152.ko` `usb:network` | 5568 | 3321 | 4/4/4 | 2 RX on bind + shared xHCI slot; H `0bda:8152` bcd 2000, TCR1 4c10, OCP, FIFO, carrier changes and replacement. No RX aggregation | `de24527` |

Splitting RTL8139 from the gigabit code cannot reduce the current minimum
three pages for a module using all three permission groups. Each probe
already allocates only the selected engine's DMA. The only packaged radio
firmware is [Realtek 24.11](../third_party/rtl8821ce/README.md), unchanged
from linux-firmware, under the [binary redistribution terms](../third_party/rtl8821ce/firmware.txt).
SHA-256 `2ef409bc418549fcf294061dd0cae1fc22fd9da79b60524950b25de18732f3f0`.
Missing, wrong-sized or mismatched firmware fails before DMA. See
[live driver selection](live.md#rtl8821ce-wi-fi) for radio limits.

## Reference machines

These are **third-party inventories**, not Ciel tests or claims about
every unit sold under a model name. Revisions shown are those printed
for that function, not the revision of the board. Missing revisions were
not inferred. For a new board record the PCB/BIOS versions, PCI functions,
subsystem IDs, codec, IRQ routing, BARs and firmware mode before comparing.
The Ciel `[pci ]` log gives bus/slot/function, IDs, class, revision, IRQ
and raw endpoint BARs. A Linux IRQ with IOAPIC routing need not equal a
legacy PIC line.

| Target / inventory | Reported examples | How to evaluate it |
|---|---|---|
| Socket 7 [ASUS TX97-X](https://gist.github.com/tomari/2946424) | Pentium MMX stepping 4, 82439TX@01, PIIX4 IDE/UHCI@01, DEC 21140@20, Matrox Millennium II | Try PIO, PS/2 and VBE; DEC NIC not supported. Check RSDP before APM. SB16 is an optional card, not implied by ISA |
| Slot 1 [ASUS P2B-DS](https://mail.coreboot.org/archives/list/coreboot@coreboot.org/message/NTEV6RPDC45VR54F7ATWBVLSDHJMTE2H/) | 440BX@02, PIIX4 IDE/UHCI@01, ACPI@02, Adaptec 7890, GeForce2 Ultra@a4 | Test IDE/ATAPI, not the SCSI controller. Use a listed 8255x or 3Com add-in; neither is implied by 440BX |
| Socket A [ASUS A7V133/C](http://lists.ethernal.org/oldarchives/dunlug-0212/msg00129.html) | VT8363/5@03, VT82C686@40, IDE@06 prog-if 8a, Yamaha YMF724F@03 | Check actual function 5 before expecting VIA audio. The Yamaha is not AC'97 SGD. KT266, RTL8139 and Rhine are separate cases |
| Pentium 4 [ASUS P4P800](https://www.linuxquestions.org/questions/linux-hardware-18/asus-p4p800-on-board-nic-345420/) | 82865@02, ICH5 IDE, EHCI and AC'97@02, 3Com 1700@12, RTL8139@10 | PIO for firmware IDE mode, not RAID; 1700 is not a 3C905. The 845/ICH4 combination is untested |
| Athlon 64 [ASUS A8V](https://www.seehuhn.de/pages/asus.html) | K8T800Pro, VT6420 RAID@80, VT8237 IDE@06, UHCI@81, EHCI@86, Marvell 88E8001@13 | Use the IDE path. VT6420 RAID is **not** VT6421A; the Marvell NIC is not covered |
| [nForce3 250Gb](https://lists.openwall.net/linux-kernel/2009/03/03/512) | CK8S `10de:00df@a2` class 0680, SATA `00ee,00e3@a2`, USB `00e7@a1,00e8@a2`, AC'97 `00ea@a1` | H native SATA and Ethernet; USB by class. Neither Intel nor VIA AC'97 supports this mixer/DMA function |
| [CK804](https://www.mail-archive.com/ubuntu-bugs@lists.ubuntu.com/msg2187150.html) | Ethernet `10de:0057@a3`, subsystem `10de:cb84`, SATA `0054,0055@a3`, IDE `0053@a2` | H v3 Ethernet DMA and SATA with ADMA off. These tests do not cover the second Marvell interface or proprietary RAID |
| AM3-class [ASUS M5A78L-M LE](https://github.com/linuxhw/LsPCI/blob/master/Desktop/ASUSTek%20Computer/M5A78L-M/M5A78L-M%20LE/0ED84C66B2B9/LINUXMINT-22/6.8.0-41-GENERIC/X86_64/B7CC817ED7) | RS780 `1022:9600`; `1002:4390` class 010601, OHCI 4397/8/9, EHCI 4396, HDA 4383, RTL8168@06, GF119@a1 | Check **class and programming interface**, not just the SATA name. The common SB7x0 IDs do not identify a specific SB710 stepping. No gigabit PHY or VBE guarantee |
| [ThinkPad T23](http://lab.mitty.jp/trac/lab/wiki/TipAndDoc/VM/LegacyHardware) | i830@02, ICH3-M IDE/USB/AC'97@01, SuperSavage@05, TI PCI1420, PRO/100 VE LOM@41 | Check TrackPoint ID, private EC and panel methods. This LOM is not established by discrete `1229` tests. No CardBus socket service |
| [ThinkPad T42](https://wiki.gentoo.org/wiki/IBM_ThinkPad_T42) | 855PM@03, ICH4-M USB@01, PCI4520@01, 82540EP@03, 2915ABG@05 | H [IBM `1014:0549`](https://bugs.debian.org/cgi-bin/bugreport.cgi?bug=607471) EP separately from Q EM. No 2915 firmware transport. Test AC'97 BARs, EC sharing and touchpad protocol independently |
| [Latitude D600](https://forums.fedoraforum.org/showthread.php?221002-Dell-Latitude-D600-%28BCM5705M-wired-and-BCM4306-wireless-issues%29=&p=1209570) | 855PM@03, ICH4-M IDE/AC'97@01, RV250@02, BCM5705M@01, OZ711EC1@20 | Check ALPS E7 `22-02-14`; VBE only; BCM5705M needs tg3, not b44 |
| [ThinkPad T60](https://forums.opensuse.org/t/t60-82573l-gigabit-ethernet-controller-cant-work/45551) | 945GM/PM@03, ICH7 HDA/USB@02, 82573L, 3945ABG@02, TI PCI1510 | Check `109a` revision and PHY before assuming Ethernet. Test HDA routes and LCD methods; no 3945 or bridge support |
| [Latitude D620](https://javier.rodriguez.org.mx/archive/debian-gnulinux-on-dell-d620) | ICH7-M SATA in IDE mode and HDA@01, BCM5752@02, 3945ABG@02, NVIDIA 01d7@a1 | Start with compatible PIO and VBE. BCM5752 and 3945 are separate missing drivers |

## Missing paths

The following have **no dedicated driver, file, resident pages, dynamic
allocation or implementation commit** in this release. They are not
aliases for the nearest working device.

| Requested family | Missing work / fallback |
|---|---|
| BCM57xx / `tg3` | Need gigabit status block, mailbox and firmware handoff for BCM5705M and BCM5752. No `b44` reuse |
| EMU10K1 | Needs voice page tables, FX8010 routing and board-specific codec setup; SB16 is a different DSP and DMA engine |
| TI/Ricoh CardBus | PCI scan is not socket power, bridge window allocation, secondary enumeration on insertion or safe removal |
| i810/815, i830/855/GMA | Need chipset-specific stolen-memory/GTT bounds, documented scanout and restore. No `i8xx.ko` |
| Other Rage 128, Radeon R100/R200, TNT2/GeForce 2/4 | No validated per-generation VRAM, cursor, blitter or engine recovery outside the two ATI signatures above. Keep VBE or text |
| IPW2100, IPW2200/2915, IWL3945 | No validated firmware packaging, command/event rings, RF kill or radio recovery. No firmware or CDI2 entry shipped for them |
| Atheros AR5211/2 | EEPROM, RF calibration and regulatory channel enforcement not implemented. No transmit attempt |
| Other RTL8152 revisions and RTL8153 | Separate PHY, power management, firmware patch and USB speed handling. No assumption of 4c10 register compatibility |

Partial paths also matter: no EHCI split transactions, xHCI hub routing
or UAC1 asynchronous feedback. No shared ACPI EC requiring the global lock, no vendor Fn events
or system suspend/resume. Display dim/restore on lid changes is not S3.
Only one network backend is active. Reconnection tests are not automatic
failover between independent PCI adapters.

## Register references

These specify interfaces, not evidence that every board has passed. The
relevant implementation limits are listed above and in [Live](live.md).

- PCI Local Bus 3.0 section 6.2.5 (BARs), PCI IDE Controller Specification
  1.0 section 2.2, [PnP BIOS 1.0a](https://www.osdever.net/documents/PNPBIOSSpecification-v1.0a.pdf)
  sections 4.4-4.5 and [ISA PnP 1.0a](https://www.osdever.net/documents/PNP-ISA-v1.0a.pdf)
  section 6.2. Systemboard nodes only. `pc_test.py` supplies two simulated
  nodes in the BIOS stage, not a real SeaBIOS PnP installation.
- VIA VT6421A preliminary 1.0 (2008-10-14), Silicon Image SiI-DS-0095-B2
  and SiI-DS-0103-D. VIA uses 16-byte I/O channels and BAR5 SCR stride 64;
  SiI uses command/control pairs and BAR5 status. The SATA host test checks
  inactive links, wrong classes, timeout, read/write and flush. See also
  [AMD SB7xx register reference 43009](https://theretroweb.com/chip/documentation/43009-sb7xx-rrg-pub-1-00-69305f5ae628a013625874.pdf)
  section 2.1 and AHCI 1.3.1 sections 3 and 5.
- [nForce register sources](live.md#pc-device-coverage) are independent
  driver implementations, not vendor specifications. SATA uses `010185`,
  BAR5 I/O (128 B) on CK8S or MMIO (4 KiB) on CK804, SCR stride 64.
  Ethernet uses 4 KiB MMIO BAR0, polls the PHY every 500 ms and tries a
  ring reset after 2 s without TX progress. Neither path uses an IRQ.
- UHCI 1.1, OpenHCI 1.0a sections 4-7, EHCI 1.0 appendix C, xHCI 1.1
  sections 4-7, USB 2.0 chapters 9 and 11, HID 1.11 appendix B and
  Mass Storage Bulk-Only Transport 1.0 section 5.3.4. EHCI/xHCI wait up to
  100 x 10 ms for BIOS ownership. UHCI transfer timeout is 5 s. An xHCI
  completion timeout stops the host instead of recycling live DMA.
  UAC1 uses a synchronous 192-byte OUT endpoint, 32 TDs and a maximum
  of 24 outstanding packets; [USB Audio 1.0 details](live.md#pc-device-coverage).
- Intel 8255x Software Developer Manual 1.3 chapter 6 (BAR1, 64 bytes),
  8254x Software Developer Manual and [PCIe GbE SDM 2.5](https://www.intel.com/content/dam/www/public/us/en/documents/manuals/pcie-gbe-controllers-open-source-manual.pdf)
  (BAR0, 128 KiB). Polled queues; 82573L allows 10 ms to drain PCIe and
  120 ms for NVM auto-read. Host tests inject failure at all 34 DMA allocations.
  The [82540EP I/O reset](live.md#pc-device-coverage) also requires a
  64-byte BAR2, 64-word EEPROM checksum and copper PHY `0141:0c2x`.
- 3Com 89-0766-000 and [89-0931-000](https://people.freebsd.org/~wpaul/3Com/3c90xc.pdf)
  (I/O BAR0, 64/128 bytes), VIA VT6102 preliminary (1999-08-01) and VT6105
  1.2 (I/O BAR0, 256 bytes), [Broadcom 440X-PG02-R](https://docs.broadcom.com/doc/1211168564625)
  sections 3, 5-7 (8 KiB BAR0). All three poll link on a one-second cadence,
  with bounded register waits rather than assumed IRQ routing.
- VIA VT82C686B and VT8235 1.22 AC'97 function 5 (BAR0, 256 bytes);
  Intel ICH AC'97 native audio mixer and bus-master registers (256/64 bytes),
  Intel HD Audio 1.0a sections 3 and 7 (16 KiB BAR0) and Creative Sound
  Blaster Series Hardware Programming Guide (DSP 4.x auto-init). The
  AudioPCI BAR0 is 64 bytes; the [converter RAM notes](https://wiki.osdev.org/Ensoniq_AudioPCI)
  are a secondary reference, not vendor confirmation of every SRC value.
- [Power and input references](hardware.md#legacy-power) cover APM 1.2,
  ACPI 6.x, ALPS, Synaptics and IBM TrackPoint. See also the
  [USB Ethernet notes](live.md#pc-device-coverage).
- [ATI register and QEMU references](hardware.md#display-support): BAR0
  framebuffer, BAR2 16 KiB MMIO, 10000-poll idle and cache fences.
  QEMU checks the visible result in a static editor region against RAM;
  failure injection and stride rejection use the host models.
