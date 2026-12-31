# Live system and boot diagnostics

`make` builds `build/ciel.iso` with no writable disk selected. `make run`
uses that image with `DATA=ram` or when `DATA=auto` (default) cannot find
`mkfs.ext2`. Otherwise [the launcher](../tools/run_profile.py) creates
a temporary 128 MiB EXT2 image, packages a matching CD with its UUID,
and attaches the disk via VirtIO. `DATA=disk` requires `mkfs.ext2`.
This does not modify the release ISO or select an existing disk.
The temporary home survives a guest reboot but not QEMU exit.

Leave the Live medium attached while using it. On CD the
BIOS reads only `/boot/ciel-boot.img`: a 4096-byte El Torito stage, the
sector-padded kernel (without BSS or debugging sections), and one sector
for the AP trampoline. The loader checks the kernel's entire in-memory
range including BSS. It masks interrupts only during each 32 KiB or smaller
flat-segment copy, not during BIOS disk reads. This prevents a BIOS IRQ
from reloading the destination segment with a real-mode base.
The v7 handoff is 4084 bytes, with a 128-byte command
line, 128 E820 slots, BIOS drive at 3224, driver-index digest at 3228 and
an optional framebuffer at 3260, and the monitor and candidate sizes at
3284 and 3288. A count at 3292 precedes up to 128 validated width, height
and depth triples at 3296. An 18-byte optional APM record follows at
4064. A 16-bit count at 4082 gives the size in bytes of the current
PnP BIOS system nodes at 20000h (up to 32 KiB in reserved low RAM;
zero if absent, ffffh on an incomplete enumeration). Rebuild loader and kernel together; the
kernel requires an exact size and version match.
The two legacy initrd bounds must be zero. No TAR is imported, borrowed,
reserved or freed. Recovery documents are embedded independently.

`build/rootfs/` is incremental staging, **not** a recursive packaging
source. `build/live.list` and `build/test.list` enumerate files. The image
builder adds the boot images, boot catalog and `/system/live.id`. Tests,
fixture libraries and the self-test menu are absent from production.
`xorriso -J` and the kernel's read-only ISO9660 driver use the Joliet
supplementary descriptor (`%/E`) rather than legacy uppercase aliases.
The generator emits names without ISO version suffixes in that namespace.
The reader supports single extents, not interleaving, multi-extent files,
Rock Ridge links or arbitrary third-party ISO layouts. Legacy ATAPI PIO
uses READ CAPACITY and READ(10), 2048-byte sectors and bounded polling.
For files of at least 32 KiB, aligned reads of two or more whole sectors
go directly into the destination (including 4 KiB text faults). IDE groups
up to eight sectors per packet. Short reads and tails use the sector cache.

## Display selection

Enter and the menu timeout use the same selection. The loader reads the
first preferred timing from a checksum-valid EDID base block via VBE/DDC.
It ranks the BIOS modes that fit the monitor, preferring the same aspect
ratio (within 1/32), then more pixels, then 32-bit color at equal size.
Without monitor data the automatic BIOS choice on VirtualBox and SVGA II
uses a window-sized fallback up to 1280x800, not the largest VRAM canvas.
This is not a limit on the desktop resolution.
Bochs/QEMU and VirtualBox VGA use DISPI to try the exact preferred size
and then the ranked size. Other adapters use the firmware framebuffer.

The loader checks the pitched framebuffer against reported VRAM and
budgets four bytes per pixel in RAM, even for RGB565. It allows up to
one third of the contiguous range above the kernel, leaving at least
4 MiB for startup and applications. The kernel checks that at least
3 MiB will remain after allocating the back buffer once drivers and
services have started. If no usable mode fits, Ciel keeps the console.

To request a particular firmware mode, press a function key in the menu:

| Size | 32-bit XRGB8888 | 16-bit RGB565 |
|---|---|---|
| 640x480 | F2 | F5 |
| 800x600 | F3 | F6 |
| 1024x768 | F4 | F7 |

The loader checks at most 256 firmware modes, from 640x480 up to 4096
pixels on each axis. For VBE 3 it checks linear stride and color fields,
not the banked ones. Unavailable manual modes fall back to automatic
selection. Manual selection still respects the memory budget.

The loader passes a physical address, dimensions, pitch, depth and RGB
shifts. The kernel validates the format and range against usable RAM and
the user mapping before drawing. Boot output and the low-memory/recovery
console draw directly with the existing 8x16 font. The desktop copies dirty
rows at the reported pitch. RGB565
conversion happens at presentation: the compositor still uses 4 bytes
per pixel (3 MiB for 1024x768). Try 640x480 at 8 MiB and 1024x768 at
16 MiB. No VBE calls are made in protected mode. UEFI starts in the GOP mode.

### Changing the active display

Settings uses `CIEL_IOCTL_DISPLAY_LIST` to read the current mode and the
profiles that the active driver can set. A firmware-only display exposes
just the active mode. DISPI and VMware SVGA II can change the mode after
boot. Programmable virtual displays add common sizes such as 960x540,
1280x720 and 1920x1080 independently of the firmware list. The kernel
filters modes by physical monitor bounds where applicable, driver limits
and available buffer space. `CIEL_IOCTL_DISPLAY_APPLY`
rechecks the full tuple, including depth and timing, before programming
the device. The old buffer stays allocated until the driver confirms
the change. A rejected mode triggers a restore attempt. Smaller modes
release whole pages beyond the new end of the back buffer. Larger modes
try to extend it in place before allocating a replacement; a listed mode
may still fail if the free frames are fragmented. Changing only the output
depth does not resize the 32-bit back buffer. The compositor redraws the workspace
and the window manager brings off-screen windows back into view.

`make run` prefers QEMU `virtio-vga` for local windows. Headless and VNC
runs keep standard VGA unless overridden. With no DDC timing, the automatic
VirtIO boot choice is bounded at 1280x800, or smaller on low memory.
The VGA-compatible device (`1af4:1050`, class 0300) uses DISPI for fallback.
With no VGA controller, `-vga none -device virtio-gpu-pci` (class 0380)
can instead drive the primary display at the negotiated 32-bit boot mode.
It has no linear fallback or live mode changes. If the first transfer fails,
the kernel releases the buffer and tries a smaller mode or the text console.
Firmware menus and text output may not be visible without VGA; use serial logs.
At 32 bpp it attaches the contiguous compositor buffer to a VirtIO resource,
transfers damage and flushes once per frame. Up to eight dirty transfers
share one queue notification. The guest waits for transfer completion
before reusing the pixel buffer, but can continue while the host flush or
cursor move is outstanding. The two split queues cost a
single 4 KiB page; the optional 64x64 cursor uses another 16 KiB. A failed
resource or queue setup falls back to the linear framebuffer. RGB565 uses
that framebuffer directly. Mode changes reset DMA before releasing pages.
On 2D devices with INTx and at least 6 MiB free, a 256 KiB staging region
allows small updates to outlive the frame. Ciel checks the returned fence
before flushing or reusing that region. Larger frames retain direct DMA.

`make run VGA=virgl` requires QEMU `virtio-vga-gl`, GTK with GL support and
a working host OpenGL renderer. A VirGL context copies clean window content
through a temporary host texture to handle overlapping moves. A clean
topmost resize with a hardware cursor can retain the original content there
and issue scaled blits until a new client frame arrives. Outside a resize,
the compositor can identify a large uniform region from its solid tiles.
VirGL uploads one pixel and stretches it through the existing temporary
texture instead of uploading the region. Overlapping damage cancels the
hint and ordinary DMA handles the area. Ciel still
draws widgets in software; this is not a user-space OpenGL implementation.
If the host uses a software renderer such as llvmpipe, the default 2D mode
can be faster. If QEMU cannot initialize GL, use `make run VGA=virtio`.

`make run VGA=qxl` uses the primary QXL adapter's VGA aperture, including
DISPI runtime modes when available. This works with a SPICE display
backend but does not submit QXL drawing orders or support secondary QXL
devices. Intel GMA 950, Intel HD and AMD Radeon rely on a compatible
BIOS VBE framebuffer. Two [ATI modules](hardware.md#display-support)
can accelerate copies and fills at the original firmware geometry:
Rage 128 Pro PF and Radeon RV100 QY revision 00. Other models use CPU uploads.

Workstation can track framebuffer writes directly. QEMU's SVGA II model
uses FIFO commands and only accepts 32-bit runtime modes. Ciel takes
over matching 32-bit firmware geometry on legacy FIFO devices advertising
2D operations. Clean top-window moves use `RECT_COPY` (excluding the old
software cursor, taskbar and overlays); large uniform tile interiors use
`RECT_FILL`. With cursor bypass support the FIFO defines a monochrome sprite
and register writes move it independently of window uploads.
The CPU keeps the system-memory back buffer coherent. The driver waits
for completion before overlapping CPU writes. Missing capabilities or a
full FIFO fall back to CPU uploads; a timeout disables blits for the boot.
DISPI (including VBoxVGA), traces-only and plain VBE use CPU uploads. One
batch describes all dirty regions in a frame. If there is insufficient
room, the driver requests one full refresh instead, retrying on the next
presentation when even a single command cannot fit. Both
virtual adapters control their own refresh timings (`hz = 0`); this is
not a request for a particular refresh rate on the host monitor.

## PC device coverage

These are emulated configurations, not a physical hardware compatibility list.
For example, to try SATA optical boot with an xHCI keyboard and mouse,
HDA playback and RTL8139 networking without a writable disk:

```sh
qemu-system-i386 -machine q35 -m 8 -cdrom build/ciel.iso -vga std \
  -device qemu-xhci,id=u -device usb-kbd,bus=u.0,port=1 \
  -device usb-mouse,bus=u.0,port=2 -device intel-hda \
  -audiodev none,id=pcm -device hda-output,audiodev=pcm \
  -nic user,model=rtl8139,restrict=on -serial stdio
```

The production ISO with this combination reached an 800x600 desktop with
3920 KiB free. Ctrl+Alt+T opened Terminal and `ifconfig && cat /system/live.id`
completed with both processes returning zero. The `none` backend is silent;
the separate HDA tests capture output to a temporary WAV file.

- PCI IDE (class 01.01): use each enabled controller's firmware mode per
  channel, BAR0/1 or BAR2/3 in native I/O mode, legacy addresses otherwise.
  No mode switching, RAID programming or bus-master DMA. Without PCI IDE
  the two ISA channels remain available. LBA28/LBA48, 512-byte disks and ATAPI.
- Pre-AHCI SATA: only active links set up by firmware. VIA VT6421A
  (`1106:3249` rev 80h) requires IDE class, native mode and enabled ports.
  SiI3112A (`1095:3112` rev 01h/02h) and SiI3114 (`1095:3114` rev 02h)
  require class 018000 and the latter uses serialized master/slave mapping.
  Both families require Gen1. `sata-nv` requires native IDE `010185` with
  six disjoint assigned windows and stopped bus-master engines. The
  [nForce3](https://lists.openwall.net/linux-kernel/2009/03/03/512)
  `10de:00e3/00ee` rev a2h uses a 128-byte I/O BAR5 and Gen1;
  [CK804](https://www.mail-archive.com/ubuntu-bugs@lists.ubuntu.com/msg2187150.html)
  `10de:0054/0055` rev a3h uses an enabled 4 KiB memory BAR5, Gen1 or
  Gen2 and no ADMA or posted write buffers. These IDs do not fall through
  to generic IDE on an unknown revision or a failed probe. The driver
  reads SStatus at offsets 0 and 40h and selects only master on each port.
  No public NVIDIA programming manual was available; cross-checked with
  [sata_nv](https://github.com/torvalds/linux/blob/v6.12/drivers/ata/sata_nv.c)
  and [FreeBSD ATA](https://github.com/freebsd/freebsd-src/blob/main/sys/dev/ata/chipsets/ata-nvidia.c).
  No RAID class, PHY setup, hotplug, DMA or mode switching. Host models
  exercise PIO read/write/flush, not physical disks or boot ROMs.
- AHCI: ICH9 on Q35, SATA disks and 2048-byte ATAPI media. No NCQ, port
  multipliers, SATA disk hot-swap or native SATA bootloader. Data CD/DVD
  insertion is polled on non-system IDE and AHCI optical drives. ISO 9660,
  Joliet and physical-partition UDF are read-only. El Torito
  still requires the BIOS to read the initial optical image.
- PCI SDHCI: single-block PIO, 3.3 V, one data line, SD v2 cards.
  No MMC, SDIO, UHS or DMA. QEMU `sdhci-pci` and `sd-card` exercise FAT I/O.
- USB: `piix3-usb-uhci`, `pci-ohci`, `usb-ehci` and `qemu-xhci`. Attach directly
  at boot or during use; QEMU can insert a hub if ports are left implicit.
  UHCI and OHCI also accept one external full-speed hub per controller
  (up to eight ports, one level). The BSP polls port status, resets new
  children and retires interrupt transfers before reusing their addresses.
  PIIX3/4 disable legacy USB SMI traps before resetting UHCI.
  EHCI handles high-speed devices, not full/low-speed devices without
  a supported companion. One interface per device, up to four BOT disks
  (512/4096-byte sectors, 2048-byte read-only), boot keyboards, relative mice and QEMU's six-byte `usb-tablet`
  reports. Local VirtIO and VMware runs use this absolute device to avoid
  pointer capture and warping. Relative mouse speed does not apply. No general report
  descriptor parser, EHCI/xHCI external hubs, UAS or SuperSpeed streams. The first usable
  default interface wins. BOT reset recovery clears both endpoint halts.
- USB audio: UHCI can reserve one 192-byte isochronous OUT transaction
  per 1 ms frame, before the existing HID or synchronous chain. The
  `audio/usb-audio.ko` module selects a single UAC1 AudioStreaming
  alternate with synchronous 48 kHz stereo S16, a linked USB input
  terminal and speaker output, and an optional feature unit. No clock
  feedback, multi-channel profiles, device mixer changes or recording.
  Ciel applies gain and rate conversion in software. It retires PCM only
  after completed transfers. A missed completion for 100 ms, a short
  packet or removal stops the queue and invalidates the writer; the new
  device needs a new open. The BSP unlinks the schedule before returning
  DMA. See UHCI 1.1 sections 3 and 4, USB 2.0 section 5.6 and the
  [USB Audio 1.0 class and format descriptors](https://www.usb.org/document-library/audio-devices-rev-10-and-adopters-agreement).
- USB Ethernet: `network/cdc-ether.ko` uses an xHCI root port, one
  communications-class device and the [CDC ECM 1.2](https://www.usb.org/document-library/class-definitions-communication-devices-12)
  Union, Ethernet and data descriptors. It selects a 64- or 512-byte
  bulk pair, requests the alternate interface and sets the packet filter.
  The two halves of the slot bounce page hold one RX and one TX frame.
  No RNDIS, notification endpoint, carrier detection or automatic failover
  between adapters. A reconnect requests a new DHCP lease.
- `network/asix.ko` uses the same xHCI transport, not the ECM protocol.
  Only [AX88772A](https://static.datasheets.com/doc/14767307-asix-ax88172atf-ds.pdf)
  high-speed `0b95:7720`, bcdDevice 0001, chip code 10h, PHY 003b:1861
  at address 10h and the [single-interface endpoint layout](https://gist.github.com/typelogic/909e5f2ed5b800b888851ccd06d50298)
  match. The BSP polls MII at 500 ms intervals; a negotiated link requests
  DHCP. The network worker checks complementary lengths and unpacks
  word-aligned frames from 2 KiB bursts. EP0 uses the spare 1 KiB after
  the slot rings, never the asynchronous RX/TX page. Host model only:
  no hardware timing, external PHY, split frames, forced links, other
  chip codes or USB 1.x. The public A datasheet omits register details;
  see [AX88772 section 6.2](https://dtsheet.com/doc/614002/asix-ax88772)
  for common requests and [ASIX definitions](https://github.com/torvalds/linux/blob/master/drivers/net/usb/asix.h)
  for revision-specific constants. No vendor driver is linked.
- `network/rtl8152.ko` uses the [RTL8152B high-speed descriptors](https://github.com/raspberrypi/linux/issues/3310)
  (`0bda:8152`, bcdDevice 2000h, device class zero, configuration 1,
  vendor interface with bulk IN 81h and OUT 02h). It reads PLA TCR1
  and accepts only silicon 4c10h before writing any vendor register.
  It uses the onboard ROM, not a firmware patch or the second ECM
  configuration. The driver verifies RX aggregation is disabled, uses
  24-byte RX and 8-byte TX headers, strips the FCS, and polls the 10/100
  link every 500 ms. No RTL8153, USB 1.x, offloads, VLAN or wake support.
  Host model only; register references are [FreeBSD ure](https://github.com/freebsd/freebsd-src/blob/releng/14.2/sys/dev/usb/net/if_urereg.h)
  and [Linux r8152](https://github.com/torvalds/linux/blob/v6.12/drivers/net/usb/r8152.c),
  not a public vendor programming manual.
- HDA: QEMU `intel-hda` with `hda-output` and `ich9-intel-hda` with
  `hda-duplex`. A host controller model exercises the AMD/ATI and VMware
  matches with a shared synthetic codec, a digital pin before a speaker
  or headphone, a cyclic selector graph and a missing response. It does
  not model chipset quirks or analog wiring. One analog stereo output;
  no input, jack switching, digital passthrough or vendor-specific setup.
- VIA AC'97: function 5, `1106:3058` (SGD) and `1106:3059` revisions
  30h/50h/60h (DXS0). The host model checks both 48 kHz stereo DMA
  layouts, not the analog path. VT8233A lacks DXS0 and is excluded.
- AudioPCI: ES1370 (`1274:5000`) and ES1371 (`1274:1371`) stereo
  playback. QEMU exposes ES1370. A register model checks the separate
  AK4531 and AC'97 paths, including ES1371 converter RAM, busy timeout,
  DAC2 wrap and the Workstation exclusion. No ES1371 audio was captured.
- 3Com: `3c59x.ko` uses the 3C900-TPO link beat, the external 3C905-TX
  MII or the internal 3C905B/C-TX PHY. The [3C905C-TX](https://people.freebsd.org/~wpaul/3Com/3c90xc.pdf)
  path requires `10b7:9200` revision 78h, EEPROM product 9200h, zero failure
  level and the bus-master and no-length capabilities. It uses Type 0
  descriptors with download polling disabled. The original 64-byte port map needs
  a FIFO threshold and an even length in the download header. These paths
  use a host register model, not a QEMU NIC or a physical card.
- [BCM4401-B0](https://docs.broadcom.com/doc/1211168564625) (`b44.ko`):
  `14e4:170c` revision 02h, 8 KiB memory BAR0, Ethernet window at
  18000000h and a populated SPROM. Requires the internal PHY with
  auto-negotiation enabled and the PCI client DMA aperture at 40000000h.
  The module polls the descriptor offsets and PHY, with interrupts masked.
  One frame per buffer, no jumbo frames. Host model only. No BCM4401 AX,
  I/O-space window, external PHY, or BCM57xx support.
- `network/nforce-net.ko`: the CK8S `10de:00df` rev a2h and CK804
  `10de:0057` rev a3h in the nForce inventories above report class
  `068000`, not Ethernet class `020000`. The driver requires an idle
  engine, 4 KiB BAR0, a valid station address (including the reversed
  BIOS layout) and a responding, already auto-negotiating copper PHY.
  It polls for full-duplex 10/100/1000 links. The two host models
  exercise 8- and 16-byte descriptors, 32-bit DMA, link changes,
  stalled TX, errors and removal. No physical validation, PHY tuning,
  offloads, jumbo frames or interrupt routing. No public NVIDIA register
  manual was found; the interface references are [FreeBSD nfe](https://github.com/freebsd/freebsd-src/tree/releng/14.2/sys/dev/nfe)
  and [Linux forcedeth](https://github.com/torvalds/linux/blob/v6.12/drivers/net/ethernet/nvidia/forcedeth.c).
- Networking: PCnet (`1022:2000`), RTL8139 and Intel 82540EM/82545EM
  (`8086:100e` and `8086:100f`) with QEMU user networking. RTL8168 and RTL8169
  use a basic descriptor and PHY path. Only the ring logic was host-tested:
  QEMU here has no matching gigabit device. Revisions needing firmware or
  vendor-specific PHY setup may not establish a link.
- PRO/100, PCnet, Realtek, 3Com, Rhine and BCM4401 undo PCI decoding
  changes on failed startup. Once a device has seen ring addresses,
  rollback and driver removal stop the engine and clear PCI bus mastering.
  Failed readback leaves the pages reserved rather than reusing memory
  reachable by DMA. These paths do not implement PCI hotplug or live
  module unloading.
- `network/e1000.ko` also handles the [ThinkPad T42 inventory](https://bugs.debian.org/cgi-bin/bugreport.cgi?bug=607471)
  82540EP `8086:101e` revision 03h, function zero, IBM `1014:0549` only.
  Requires a 128 KiB BAR0, 64-byte I/O BAR2, no SMBus/ASF management,
  a valid 64-word EEPROM sum and an auto-negotiating copper PHY `0141:0c2x`.
  Both resets use the I/O address/data pair to avoid the trailing MMIO
  write in [Intel erratum 1](https://www.intel.com/content/dam/www/public/us/en/documents/specification-updates/82540ep-gigabit-ethernet-spec-update.pdf).
  See [8254x SDM](https://www.intel.com/content/dam/doc/manual/pci-pci-x-family-gbe-controllers-software-dev-manual.pdf)
  sections 5.6.35, 13.2.2 and 13.4.7.1. The EP was host-modeled, not
  tested on hardware or inferred from the QEMU EM.
- `network/e1000e.ko` uses PCIe legacy descriptors for 82574L
  (`8086:10d3`, QEMU) and the unmanaged 82573L (`8086:109a` rev 00h,
  host model). The latter needs working NVM and copper auto-negotiation.
  It drains outstanding master requests before reset, requests MDIO
  ownership and leaves the reserved `CTRL_EXT` driver-load bit alone.
  See the [Intel PCIe GbE SDM 2.5](https://www.intel.com/content/dam/www/public/us/en/documents/manuals/pcie-gbe-controllers-open-source-manual.pdf),
  sections 5.6, 6.1.8, 13.3 and 14. No AMT, forced links or dock switching.
- Experimental [RTL8821CE Wi-Fi](#rtl8821ce-wi-fi) (`10ec:c821`, PCIe).
  The station and frame codec have simulated tests, not a physical link test.

### RTL8821CE Wi-Fi

Boot the normal modular image and check `wifi status`. The RTL8821CE driver
uses BAR2, 32-bit DMA and firmware from the read-only system volume. A missing
adapter, bad firmware digest or failed hardware initialization leaves Wi-Fi
unavailable. Check COM1 for `[wifi]` and `[mod ]` messages. Ciel uses one
network adapter at a time; an active e1000 takes priority. A VM with a virtual
Ethernet adapter does not see the host's wireless card.

The desktop network indicator starts a passive scan when disconnected.
It lists up to 16 distinct advertised SSID/security pairs on channels 1-11
and 36, 40, 44 and 48. Refresh to repeat the scan. Selecting a network opens
a confirmation or masked password dialog; credentials are not saved. The
Wi-Fi icon indicates link state, not measured signal strength. Disconnect
before switching networks. Ethernet and Wi-Fi cannot be used simultaneously.

```
wifi connect "My network"
wifi status
ifconfig wlan0
wifi disconnect
```

`connect` requires WPA2-Personal with CCMP for both pairwise and group
traffic. Enter an 8-63 byte passphrase at the terminal, not on the command
line. The terminal derives the PSK; no wireless profile is saved. Key
negotiation needs a working system entropy source. DHCP starts automatically
after association and key setup. If it times out, retry with `dhcp wlan0`.

There is no automatic security downgrade. `wifi open SSID` explicitly
chooses an unencrypted network. For obsolete equipment only, `wifi wpa SSID`
requests WPA-Personal/TKIP and `wifi wep SSID` requests open-system WEP
with key 0 (10 or 26 hexadecimal digits). **WEP and WPA/TKIP are insecure.**
These compatibility paths are experimental, not a certified supplicant.

The driver listens for a broadcast SSID on channels 1-11 and 36/40/44/48,
using 20 MHz and legacy rates. Only use channels permitted in your region.
There is no full regulatory database, DFS, HT/VHT rate negotiation, hidden
SSID, enterprise authentication, WPA3, mandatory protected management frames,
roaming or power saving. Board calibration, radio coexistence, RF output and
real access point interoperability still need physical testing. Other RTL8821
variants, including USB and SDIO, do not match this module.

`make test` exercises the rings and frame processing with synthetic input.
`make -j16 build/tests/wifi-radio.ko build/ciel.iso` followed by
`python3 tests/qemu/wifi_test.py build` runs the CLI, desktop scan, association and DHCP
against an in-memory access point in a disposable image. Neither the normal
nor the test ISO includes that radio.

### VirtualBox

Use legacy BIOS, an IDE optical drive and the Live ISO. VirtualBox 7.2.8
on Linux reached the 800x600x32 desktop and opened Task Manager with
8 MiB of RAM, 16 MiB of VRAM and 3D disabled on all three controllers:

- VBoxVGA and VBoxSVGA (`80ee:beef`) use DISPI and probe for HGSMI.
  When the host accepts VBVA, Ciel uses the last 128 KiB of available
  VRAM for adapter information and a dirty-rectangle ring. The CPU still
  writes pixels. Insufficient VRAM, rejected setup or ring congestion
  leave conventional DISPI write tracking in place. The serial log should
  report `16384 KiB VRAM`. A 32-bit data port read returns the byte
  count; the Bochs size register instead counts monitors on these devices.
- VMSVGA (`15ad:0405`) uses SVGA II with framebuffer write tracking
  (`traces`). An empty FIFO sync makes the host apply new geometry; pixel
  updates do not use the legacy rectangle FIFO tested with QEMU `-vga vmware`.

Ciel registers graphics support on VMMDev (`80ee:cafe`) and polls for
primary display size requests during login, setup and desktop use. Enable
**View > Auto-resize Guest Display**. No separate Guest Additions image
is required. A requested size need not match a listed mode. The adapter,
VRAM and contiguous back-buffer checks still apply. Changes are deferred
during pointer capture and screen sleep.

To repeat the check, boot the default entry, sign in to the Live session
and press Ctrl+Shift+Esc. Check both the window and the mode in the COM1 log.
Alternatively, run `python3 tests/vbox_display.py` on a VirtualBox host.
Set `VBOXMANAGE` to the executable path if needed. It creates isolated
diskless VMs in a new directory under `build/`, expects VBVA on both
DISPI controllers, and checks the dimensions of host screenshots after
size requests including 753x509 at 8 MiB and 1173x731 at 32 MiB.

### VMware Workstation

Use legacy BIOS, a connected sound card and an Ethernet adapter connected
to NAT. The boot log reports the driver and PCI ID for each device.
Enable automatic display detection in Workstation. With a 3 MiB virtual
framebuffer, Workstation 25 on Windows with Hyper-V has aborted in
`ulm.c:544` switching to 1024x768x32. Ciel leaves an extra page in
reported VMware VRAM. Use F3 to recover if necessary.

If DDC is absent, Ciel queries VMware's `GETSCREENSIZE`. Some versions
return no host size, even with automatic detection enabled. Ciel then
prefers 16:9 modes and 32-bit color over the largest virtual canvas.
For live resizing, enable **Autofit Guest**. Ciel checks the VMware
interface and registers the single-screen `Resolution_Set` capability
on the toolbox channel. The automatic option is available only when
registration succeeds. The GuestRPC protocol has host model tests;
QEMU's SVGA II device tests the video path, not Workstation integration.

The VMware ES1371 is deliberately left unbound: starting DAC2 has been
followed by a stalled VM and an incomplete device reset. The alternative
is VMware HD Audio (`15ad:1977`, `sound.virtualDev = "hdaudio"` in the
powered-off VM's configuration). Its codec routing still needs confirmation
on Workstation. Do not change a running or suspended VM's configuration.

`No active driver` means the device was enumerated but did not bind.
`DHCP pending` means the desktop or text console can start while the
network worker retries. `No DHCP lease` means the driver is active but
has no address. If the virtual switch came up late, run `dhcp` in Terminal
or retry from Settings > Network.

In Terminal, `ifconfig` shows the assigned address and gateway. Use `ping`
with that gateway address to test the local link without relying on DNS.
Run `doremi` to play a scale through the PCM output; `beep` uses the PC
speaker instead. VMXNET3 is unsupported. The 82574L path has not been
verified against VMware's e1000e implementation.

## Root selection

The BIOS drive number is logged, not interpreted as a kernel device ID.
The system volume and the RAM-backed `/` namespace are distinct:

- `--root live` (default) becomes `root=live:<32 hex digits>`. The ID is
  the first 128 bits of SHA-256 over the sector-padded kernel and, for
  every member in sorted order, its NUL-terminated name and SHA-256.
  The same bytes in hex form are stored in `/system/live.id`. Labels
  and enumeration order do not decide the match.
- [Installer](guide.md#install-and-update-ciel) uses `root=disk:<Live ID>`
  and `ciel.data=<root UUID>`. They select one mount for the system
  and the profile. Other installations remain
  reserved, even on a Live boot with the same ID.
- `make root-iso ROOT=UUID=<ext2-uuid>` builds `build/ciel-root.iso`.
  The firmware still boots the CD; Ciel reads `/system` and `/apps` from
  the unique clean EXT2 volume with that UUID. It is never made writable.
  The selector uses filesystem UUID, not partition GUID. `make storage-test`
  exercises this path with a disposable populated EXT2 image and a
  file absent from the CD. This is not an installer.
- `make data-iso DATA_UUID=...` remains an independent opt-in writable
  profile, not a system selector. It requires its own marked EXT2 or
  [journaled EXT4 volume](guide.md#create-an-account-volume).

The selected system must have `/system/bin/shell.elf`, `/system/bin/corebox.elf`, `/system/lib`,
`/apps/terminal.app/manifest` and, for the test kernel, `/tests`. Its
mount stays pinned, hidden from `/volumes`, and its managed directories
replace the seed trees before catalog discovery. `/users`, `/config`,
`/data`, `/tmp`, `/run` and `/shared` start in RAM. A selected data
profile supplies the first three and merges global apps with factory
bundles. Neither the app loader nor `dlopen` needs a device name.

### UEFI boot

The release and test ISOs include a second El Torito entry, a small FAT12
EFI System Partition (ESP) also visible as type `EF` on raw USB media.
The [loader](../boot/uefi/loader.c) at `\EFI\BOOT\BOOTX64.EFI` reads
`\CIEL.BIN` from its own filesystem. Its first sector contains the kernel
size, entry, end, command line and driver digest. The remaining bytes are
the same kernel and AP trampoline as the BIOS payload. The loader obtains
the current GOP framebuffer, ACPI 2.0 table and final memory map, exits
boot services and enters the i386 kernel with the v7 handoff. There is no
firmware dependency after this transition. The BIOS menu is not used.

Require x64 firmware, Secure Boot disabled, a linear RGB/BGR 32-bit GOP
framebuffer below 4 GiB and the low memory used by the i386 entry point.
The firmware must accept the small FAT12 ESP and the removable-media
fallback path; Installer does not modify NVRAM. Firmware requiring a FAT32
ESP on fixed disks is not covered. PCI controller registers must also be
below 4 GiB. In particular, QEMU's xHCI can require
`-fw_cfg name=opt/ovmf/X-PciMmio64Mb,string=0` under OVMF.

`make uefi-test` uses `qemu-system-x86_64`, 128 MiB RAM and Fedora's
`/usr/share/edk2/ovmf/OVMF.stateless.fd` (`edk2-ovmf`). Set `OVMF` to
another combined non-Secure-Boot firmware image if necessary. It tests
CD and USB startup, then installation, first login, a Live update and a
second boot without the CD. The small BIOS test machines do not run OVMF.

### BIOS disk layout

`build_image.py` places [a BIOS MBR](../boot/bios/mbr.asm) in the unused
ISO system area. Its `CIELISO1` header contains the build ID, the 512-byte
LBA of the El Torito stage and CRC32 values for sector zero and the
remaining ISO bytes. A raw Live disk uses that entry directly. The MBR
relocates to 0600h and reads the 4 KiB stage to 7c00h. It supplies the
absolute stage LBA and optional profile selector in RAM. The stage then
translates optical reads to BIOS disk sectors without changing the kernel
handoff. The ISO9660 driver uses byte offsets on either medium.

An installed `CIELHD01` disk has exactly two partitions. Boot starts at
sector 64 and contains only the selected boot payload. For BIOS this is
the El Torito stage, kernel and AP trampoline. For UEFI, it is the GPT ESP
with the installed root and profile selectors in the `CIEL.BIN` header.
The root starts at the next MiB boundary. It contains `/system`,
`/apps`, the optional test tree and the profile directories. Ciel seals
the factory trees before enabling writes to the same mount at login.
Installer supports EXT2, journaled EXT4, FAT16, FAT32, exFAT and managed
NTFS. The MBR records the format at offset 436 and UEFI flag at 444.
EXT uses the filesystem UUID; NTFS uses its zero-extended 64-bit serial.
Installed FAT
volumes store `CIELFAT1` and a 16-byte UUID in the unused boot code
area at offset 96 (128 on exFAT, covered by the VBR checksum).
GPT is required for UEFI or disks exceeding the MBR sector limit.

Updater verifies the Live payload CRC before modifying the installed disk.
It marks the offline root with `.ciel-updating`, synchronizes only the
factory trees, flushes them, then writes and verifies Boot and the MBR.
It removes the marker last. An incomplete update blocks normal startup
until retried from Live. This is not a journal or a rollback mechanism.
The CRCs detect accidental damage, not malicious media.
`tests/qemu/installer_test.py` exercises this path
on a new temporary image, including CD-free disk and USB boots. Pass
`build --large` to that script for a sparse 4 TiB target (allow several
minutes and about 1.4 GiB of temporary filesystem space).

Installer writes `CIEL-DATA-0` (`CIEL-JOUR-0` on EXT4) and empty profile roots. Only a selected
standalone installation can enter setup. The first user becomes the
administrator; the kernel writes the home and account records, flushes
them, then changes the marker to `CIEL-DATA-2` or `CIEL-JOUR-2`.
The hidden `.ciel-keyboard` stores the initial pre-login keyboard layout.
Separate CD-selected `--live` development profiles remain unchanged.

If the system cannot mount or the console cannot launch the shell, the VGA
monitor only supports `mem`, `retry` (retry the shell on the mounted root),
`reboot` and `shutdown`. It does not search other volumes for executables.

Look for `[disk]`, `[root]`, `[mod ]`, `[ld  ]`, `[page]` and `[mem ]`
in serial output. A missing, invalid or ambiguous root (including two
identical CDs) starts the diagnostic console; no fallback to the first
disk. A failed optical transfer marks the device removed. Cached pages
may continue to run, but uncached reads fail and a failed text fault ends
the affected process. Reboot to reselect a root; no automatic hot swap.

## Boot timing and accounts

`make BOOT=normal` shows major steps without decorative waits. `BOOT=fast`
also hides the banner and success lines. `BOOT=verbose` includes diagnostic
notes, 180 ms between boot stages and a 1200 ms hold before graphics.
The image builder emits `ciel.boot=normal|fast|verbose`. All modes retain
warnings, failures, driver waits and serial diagnostics. `[time]` milestones
use milliseconds since the kernel started the PIT, not since power-on;
they include time spent signing in. The BIOS menu has a separate
`BOOT_TIMEOUT=0..30` in approximate seconds (default 3). A pending Escape
holds the menu. Leave a nonzero timeout to reliably select recovery options.

`make installed-iso DATA_UUID=...` requires the `CIEL-DATA-2` format via
`ciel.auth=`. See [provisioning](guide.md#storage). One account signs
in before catalog discovery or any shell or desktop launch. Only that
home is projected under `/users`. `/shared` is persistent and writable
across accounts. An installed selector never accepts a legacy Live disk,
and an unavailable or invalid selected profile stops startup at a locked
monitor (`mem`, `shutdown`, `reboot`; no shell or `retry`). Boot the
normal ISO separately for a volatile Live session.

## Privileged modules

The kernel keeps the complete root path, console, interrupts, timers,
scheduler, MM, VFS, process and ELF machinery built in. By default, the
[driver catalog](hardware-catalog.md#module-matrix) puts NICs, PCM,
touchpad protocols, optional display engines and power services in modules.
`make E1000=builtin run` selects a smaller set of integrated drivers
and omits the module loader and Wi-Fi firmware.
The network stack currently accepts one active adapter.

`tools/drivers.py` emits `/system/registry/drivers.idx`. Use
`vendor:device=staged-path[,dependency.ko...]` with dependencies relative
to `/system/drivers`. Group models with commas, as in
`8086:100e,8086:100f`. The reserved pair ffff:0001 (`acpi:battery`)
matches a battery ID in a checksum-valid DSDT or SSDT.
Tags 2-9 in that namespace mean `usb:host` (preload on a watched host),
`ps2:aux`, `isa:sb16`, `apm:bios`, `acpi:lid`, `acpi:video`, `acpi:thermal`
and `ps2:synaptics`. SB16, APM and Synaptics require named devices on the
corresponding bus. ACPI tags use hints in checksum-valid firmware tables;
the interpreter verifies the namespace. `class:CCSSPP` uses two slots
`(ffff,01PP) (CCSS,0000)` and `vvvv:dddd@rr` uses `(ffff,02rr) (vvvv,dddd)`.
Both slots count against the limit. Unknown or truncated tags reject the index.
Tag 10 (`usb:network`) preloads ECM, ASIX and RTL8152 after PCI adapters,
only with a framed USB transport and no existing Ethernet or Wi-Fi driver.
Registration selects a device class; vendor requests also require the
driver's exact descriptor match. Only one adapter can own the link.
Tag 11 (`acpi:power`) matches any power hint. `power/acpi.ko` is an
explicit dependency of the four consumers; a rejected interpreter prevents
all four from starting without affecting BIOS video or PS/2.
Tag 12 (`ps2:alps`) requires a named PS/2 device with a recognized
[ALPS v2 signature](hardware.md#laptop-input), not just an auxiliary port.
Tag 13 (`usb:audio`) preloads UAC1 only on an isochronous host when
no PCI or ISA PCM driver has attached. DMA is allocated on device bind.

With [PnP BIOS 1.0a](https://www.osdever.net/documents/PNPBIOSSpecification-v1.0a.pdf)
the loader reads functions 0 and 1 (current, not next-boot resources).
The kernel publishes the original systemboard nodes and checks only their
[allocated descriptors](https://www.osdever.net/documents/PNP-ISA-v1.0a.pdf).
An exact [Creative CTL0001 or CTL0031](https://retronn.de/ftp/archiv/DirectX/dx5/directx/drivers/usa/sb16awe.inf)
assignment at 220h-22fh, IRQ 5 and DMA 1/5 selects 16-bit DMA automatically.
For a known ISA assignment, `boot/bios/build_image.py --sb16 16`
or `--sb16 8` declares ports 220h-22fh, IRQ 5 and DMA 1/5. The default
image does not scan ISA ports. A malformed, partial or conflicting resource
list blocks even a manual assignment. This checks other published ISA resources,
PCI interrupt lines and assigned I/O BARs of endpoints and PCI bridges.
An aligned PCI BAR cannot be larger than the lowest set bit of its base:
for example, 210h cannot reach 220h, but 200h might. Ciel rejects possible
overlaps rather than sizing live BARs by writing them. This can reject
otherwise usable hardware. It cannot see hidden legacy decoders and does
not perform ISA PnP isolation or program jumpers.

The little-endian CDI2 format separates module identity from hardware IDs.
Rebuild the kernel and system volume together when changing this format.

| Part | Layout | Contents |
|---|---|---|
| Header | `<4sHHHH` | CDI2, module count, match count, dependency count, zero |
| Up to 128 modules | `<64s32sHHHH` | Relative path, SHA-256, first match and count, first dependency and count |
| Up to 4096 matches | `<HH` | PCI vendor and device, or a reserved firmware pair |
| Up to 1024 dependencies | `<H` | Index of an earlier module |

Offsets count entries from zero within each array. The generator prioritizes
e1000 and RTL8821CE ahead of the fallback adapters, sorts remaining names,
visits dependencies first and rejects cycles. The loader
validates the entire directory before probing. It initializes a module at
most once, frees the index and retains successful modules for the boot
lifetime. There is no user load syscall, arbitrary search path, hot unload
or unsigned fallback. The device registry grows in groups of 16 to 256
devices and accepts 160 registered drivers, including built-ins.

The payload carries the index digest. Before relocation the loader hashes
the exact buffered object against the verified index. This protects against
substituting files **only if the BIOS payload is trusted**. The build ID
and Live marker are not signatures. There is no secure boot, anti-rollback,
or authentication of arbitrary user programs. An author who can replace
the boot image can also replace the trust anchor.

The loader accepts little-endian i386 ET_REL, at most 48 sections, 160 KiB
file and 128 KiB page-rounded allocation per module. Text, constants and
writable sections each share a separate page run, respecting section
alignment. BSS and padding start zeroed. COM1 reports the three sizes,
free frames before/after loading and the cumulative boot high-water mark.
The free-frame delta includes page tables, heap arenas and driver DMA.
Imports are limited to
`exports` in `kernel/core/module.c`, relocations to `R_386_32` and
`R_386_PC32` on bounded allocated sections. `ciel_module` supplies ABI,
compatible build string and init/rollback callbacks as defined in
`kernel/include/ciel/core/module.h`. Text and constants become supervisor
read-only before init; writable executable sections are rejected. The
non-PAE i386 MMU does not enforce NX. A failed probe frees partial DMA
allocations and driver registration is rolled back. A rejected module
does not disable the console or desktop.

## Profiles

These build choices are separate from the runtime compact/standard/expanded
policy. `make run` passes the chosen ISO to `tools/run.sh`.

| Build | Directory | Default image |
|---|---|---|
| `make` or `PROFILE=release` | `build` | `ciel.iso` |
| `make PROFILE=debug` | `build/debug` | `ciel.iso`, `-Og`, external user symbols in `symbols/` |
| `make PROFILE=minimal` | `build/minimal` | Console, shell, corebox and netutils with static TLS 1.2. No compositor or GUI apps. |
| `make PROFILE=desktop` | `build/desktop` | Desktop and all non-game applications except the browser |
| `make PROFILE=full` | `build/full` | Same components as release, including games and browser |
| `make PROFILE=test` | `build/test` | `ciel-test.iso`, fixtures and probes |

`E1000=builtin` adds a `builtin/` subdirectory. `make build/ciel-test.iso`
still builds the test variant alongside release. Inspect kernel symbols
in the corresponding `ciel.elf` or `ciel-test.elf`, not the boot image.
See [programs](programs.md#sdk-wrapper) for static and dynamic SDK usage.
`WINRUN=0` removes the runner, rule, bridges and PE test binaries. It is
the default for minimal; the other profiles default to `WINRUN=1`. Explicit
nondefault choices get a `winrun-0/` or `winrun-1/` subdirectory. For example,
`make -j16 PROFILE=desktop WINRUN=0 check-image` checks the ISO in
`build/desktop/winrun-0`. The build switch is independent of the per-user
execution setting, which starts disabled. Use `check-image` for reduced images;
the full `check` suite requires the complete desktop and games.
[Application defaults](programs.md#documents-and-defaults) live on the
same profile as user settings. They are volatile without persistent data;
neither choice changes the factory manifests on the CD.

## Memory

Executable and shared ELF headers are read by range (16 program headers
maximum). System catalog discovery does not read the ELF payloads.
Read-only library frames are shared, writable mappings private. A slot
pins the backing file and mount, distinguishing file identity and revision.
The resident table is allocated on first use. Its 32 slots bound the
simultaneous global image set, not the number installed. Each process has
separate dependency masks, generation-checked handles, up to 255 opens per
object, 32 init/fini entries each, and 12 TLS IDs in one private TLS page.
Only PT_TLS users need IDs. Cycles or depth beyond eight are rejected.
The single 4 MiB user region still limits simultaneous library spans.
The 64 KiB immediately below TLS is reserved for shared IPC mappings.
Reservation consumes no physical pages. Creating a region allocates
zeroed frames. The system caps those frames at one eighth of usable RAM
and checks for 512 KiB of headroom before allocating them.

With less than 8 MiB free, up to 64 idle shared frames are retained; the
larger budget is 256. Exceeding the budget evicts idle images. Below
512 KiB free the BSP drops idle libraries and discards clean code from
blocked processes. Below 128 KiB it also frees idle block buffers.
The block cache has 8/32/128 lazy slots: at most 16/64/256 KiB of CD
sector payload or 32/128/512 KiB of disk pages. Dirty pages are written
back before eviction and cannot be discarded by low-memory reclaim.
Releasing a heap allocation allows reuse but does not
guarantee the heap returns an arena to the PMM. Active library frames,
DMA, display buffers and the single kernel icon atlas are not disposable.

On x86, both SDK linker scripts mark the pure executable segment with
`PF_CIEL_TEXT` (`0x10000000`). Constants used by syscall copy-in are
separate. Only immutable ISO text uses demand paging. Non-present user
read faults save the process frame and return to the BSP, which fills a
zeroed frame on the next dispatch, copies the exact file intersection
and clears write permission before retrying. The fault handler itself
never issues disk I/O. The retained file is dropped on exit, kill or
failed spawn. Stack growth is bounded to 64 KiB with a guard before TLS.
SDK executables with dynamic imports can also fault in code and PLT pages.
Their constants, dynamic tables and relocation records stay resident in
a separate segment. Shared libraries and non-ISO sources still load by segment:
linking reads dynamic tables synchronously, and general kernel copy-in
cannot yet suspend and resume arbitrary faults. No swap or page-out of
dirty state. Without `CIEL_DEMAND_TEXT` the segment path remains usable.

## Measurements

For the current i586 release see the [hardware catalog](hardware-catalog.md#release-measurements).
The 4 MiB shell has 1784 KiB free without a NIC or PCM and 1360 KiB with
e1000 and AC'97. At 8 MiB the corresponding 800x600 desktop readings are
4060 and 3636 KiB. The measurements below describe earlier releases.

Historical measurements before the file-association changes. Single runs
on QEMU i386 `pc`, 1 vCPU, 8 MiB, std VGA, IDE CD, e1000,
AC97 with no host audio output, no USB disk. The earlier tree was
`909e501`; desktop and peak counters were backported only to an isolated
measurement copy. The desktop sample is immediately after initialization,
before launching any app. Peak means maximum managed physical frames
in use through that point, including reservations, not QEMU host RSS.

| Release measurement | Earlier | Live |
|---|---:|---:|
| `size` text + data + BSS, bytes | 686685 | 627109 |
| El Torito payload, bytes | 876544 | 342016 |
| initrd bytes in payload | 481280 | 0 |
| ISO bytes | 1253376 | 1529856 |
| free before graphics, KiB | 5104 | 5612 |
| free at desktop, KiB | 3228 | 3736 |
| peak through desktop, KiB | 4448 | 3940 |

`make live-memory` builds two temporary test ISOs (2332672 and 19109888
bytes) differing in one optional 16 MiB file plus derived identity and ISO
metadata. From the
desktop it opens Terminal, runs the same reader on each, checks absence
in the control and verifies every byte in 1024-byte reads through EOF
in the larger image. Both measured 5608 KiB free before graphics, 3732
at desktop, 3676 after reader exit with Terminal still open, and a peak
of 4044 KiB. No additional PMM frame was required by the directory record.
This is not a claim that adding executable bundles has zero metadata cost.

The production launcher adds UHCI and a USB disk. A separate 8 MiB run
with a disposable FAT image had 5532 KiB free before graphics, then a
4676 KiB peak through playback, closing the player and running `cat`
from Terminal. With the same devices at 4 MiB the text session ran
`cat /system/live.id` and had 1436 KiB free after it exited.

At 8 MiB in text mode the `manylibs` probe measured 5564 KiB free before
opening 14 tiny libraries plus a TLS dependency, 5324 during and 5440
after close; 30 idle shared pages (120 KiB) remained reclaimable.
Static and dynamic math probes measured 3660 and 3964 bytes by `size`;
small recovery commands stay static.

Kernel experiments used separate object trees, function/data sections,
`ld --gc-sections` and explicit `KEEP` for the trampoline. `_start` is
the script entry, driver registrations reference their tables, modules
are built separately and ring-3 constructor arrays are not garbage
collected. With the same user tree, `-O2`, `-Os`, `-Oz` and `-Os -flto`
produced boot payloads of 395264, 342016, 337920 and 333824 bytes.
All completed a Terminal `cat` of the system README in the same QMP
polling interval (about 0.12 s; not a CPU benchmark). `-Os` keeps the
direct `ld` build and broad compiler support. LTO required the GCC link
driver for an additional 8 KiB reduction and is not the default.
