# Hardware and acceleration

Ciel targets 32-bit Pentium-class PCs with a legacy BIOS, CPUID, x87 and
PSE. The QEMU tests cover a text console at 4 MiB and a desktop at 8 MiB.
These are guest RAM budgets, not requirements for the host.

The [x86 hardware catalog](hardware-catalog.md) lists reference boards,
device IDs and revisions, driver placement, disk and RAM costs, sources,
test coverage and outstanding hardware. A motherboard inventory is not
a Ciel boot result. No physical board was tested for this catalog.

**Which layer decides?** QEMU chooses how to execute the guest CPU (KVM or
TCG) and which devices to expose. Ciel chooses its CPU routines and display
driver from what the guest can see. KVM does not imply GPU acceleration,
and seeing SSE2 in the guest does not prove KVM is running.

## Check a running system

After `make run`, inspect `build/ciel-serial.log` on the host. With
`make run-serial`, the same messages go to the terminal. Example:

```text
[boot] FPU: SSE2 (FXSAVE)
[cpu ] pixel rows: SSE2, memory: ERMS
[boot] CPUs online: 2
[vgpu] 2D scanout 800x600, shared back buffer
[vgpu] hardware cursor enabled
```

`scalar` means Ciel chose the baseline implementation for that operation.
Check **Task Manager > Performance** for per-core CPU utilization and AP
dispatches, and **Task Manager > Graphics** for the active 2D/3D renderer
(`VirGL 3D`, `SVGA3D` or `Software (CPU)`), GPU engine and 3D utilization %,
draws/s, triangles/s, VRAM usage, cursor, PAT mapping, DMA traffic, GPU
copies, queue notifications and timer interrupts.
The boot log records initialization; a later mode change or device failure
can switch the active path. To confirm KVM, use QMP `query-kvm` or the
[visible drag benchmark](../tests/qemu/drag_display.py), which reports
the active accelerator.

## CPU and platform

| Capability | What Ciel uses it for | Requirement or fallback |
|---|---|---|
| CPUID | Discover the CPU and instruction sets | Required at boot |
| PSE | Map physical memory with 4 MiB pages | Required at boot |
| x87 | Floating point on the oldest supported CPUs | Required; `FNSAVE` / `FRSTOR` on the baseline path |
| FXSR + SSE | Preserve x87 and SSE application state with `FXSAVE` / `FXRSTOR` | Without both, use the x87 format |
| SSE2 | Copy and fill 32-bit pixel rows at least 64 pixels wide | Scalar for short rows or when SIMD state is unavailable |
| XSAVE + AVX2 | Check AVX, AVX2 and the CPUID.0D YMM layout, enable XCR0=7 and use 256-bit rows | FXSAVE or x87 on older processors; no AVX-512 state |
| ERMS | Enhanced `REP MOVSB` / `STOSB` for kernel copies and fills of at least 128 bytes | Ordinary byte and word operations |
| AES-NI | `libcrypto` AES-128/256-GCM, including TLS records | CPUID.1:ECX bit 25 plus SSE4.1 and SSSE3; portable AES-CT otherwise |
| PCLMULQDQ | `libcrypto` GHASH, selected independently of AES-NI | CPUID.1:ECX bit 1 plus SSSE3; portable GHASH otherwise |
| SHA-NI | SHA-224/256 compression in user-space BearSSL, including HMAC and KDFs | CPUID.7.0:EBX bit 29 plus SSSE3 and SSE4.1; scalar otherwise |
| RDSEED | Preferred CPU seed source, CPUID leaf 7 subleaf 0 EBX bit 18 | Bounded retries on carry clear, then try a complete RDRAND sample |
| RDRAND | CPU-generated random words, CPUID leaf 1 ECX bit 30 | Never executed if absent. Stuck output is rejected, including all ones after resume |
| VirtIO-RNG | Transitional PCI `1af4:1005`, one posted DMA buffer; `make run` attaches the device | Trusted hypervisor required. Can seed a Pentium on its own; short completions accumulate |
| TPM 2.0 | ACPI TPM2 methods 6 (FIFO) and 7 (direct CRB), PC Client locality zero at `0xfed40000` | GetRandom and optional ECC storage parent. CRB requires a shared command/response buffer at `0xfed40080` in the same 4 KiB window. No AML, TPM 1.2 or firmware provisioning |
| RTC | UTC wall clock for X.509 validity checks | Invalid dates stop TLS; monotonic timers remain independent |
| TSC | Measure loader, linker, page-in and optical read costs | Cycle timings report zero without TSC; the PIT still keeps time |
| MSR + PAT | Enable write combining on eligible firmware framebuffer pages | Also needs SSE, SSE2 and memory for page tables; otherwise keep default caching |
| Local APIC | Start secondary CPUs, run per-AP one-shot ring-3 preemption timers and wake idle cores with targeted IPIs | Single CPU and 8259 PIC without a local APIC |
| ACPI MADT | Enumerate processors and locate the local APIC | Boot CPU only without a usable table |
| PIT / LAPIC + `HLT` | Calibrate an always-running local timer against IRQ0; use one-shots up to 50 ms when idle on BSP and per-AP one-shots while running ring-3 code | PIT if ARAT or calibration fails. Active preemption at 1 kHz; polled HID caps sleep at 4 ms |
| PCI INTx | UHCI input completions and staged VirtIO uploads wake the BSP | Polling for EHCI/xHCI, missing IRQ routing or direct DMA |

The [kernel entropy collector](../kernel/core/entropy.c) combines complete
CPU and VirtIO samples with SHA-256. If neither succeeds, it tries TPM
GetRandom. The BSP seeds and periodically reseeds a private HMAC_DRBG;
it never initializes from the clock. Random generation and HTTPS fail
when a required seed cannot be obtained. Run `python3 tests/qemu/crypto_test.py build/ciel-test.iso`
to exercise the two CPU paths separately, short VirtIO reads, a stuck device
and a machine without hardware entropy. TCG tests the virtual CPU interface,
not the physical host generator. `ciel_crypto_features()` exposes the
user-space crypto fast paths, not the algorithms negotiated for TLS.
The kernel uses integer-only SHA-256 and DRBG code on every CPU.
`python3 tests/qemu/tpm_test.py build/ciel-test.iso` uses `swtpm` with
`-device tpm-tis` and `-device tpm-crb` and checks TPM-only entropy, legacy
sealing and [PCR-bound keys](../libraries/libcrypto/README.md#tpm-key-storage).
The latter require independent entropy and use SHA-256 policies, salted
sessions and encrypted sensitive parameters. This
does not establish compatibility with a particular physical TPM.

Online application processors (APs) execute both ring-3 user processes in
parallel (each with dynamically allocated GDT/TSS, FPU/SSE/AVX2 state and a
one-shot LAPIC timer, using soft affinity and work stealing) and kernel worker
batches (`parallel_for` for tile rows and wallpaper stripes). Single-core
systems bypass the global kernel lock with zero overhead. Filesystem and
driver I/O remain serialized via the kernel lock and BSP. The test ISO reports
`preview TSC ticks/frame` for a clipped scale.

Implementation: [CPU detection](../kernel/arch/x86/cpu.c),
[pixel routines](../kernel/arch/x86/pixels.S),
[bulk memory](../kernel/arch/x86/include/arch/memory.h),
[framebuffer mapping](../kernel/arch/x86/paging.c),
[SMP](../kernel/arch/x86/smp.c) and [idle deadlines](../kernel/sched/loop.c).

## Legacy power

Only when the loader finds **no RSDP** and the image includes `power/apm.ko`
does it try [Intel/Microsoft APM 1.2](https://pcdosretro.gitlab.io/APMV12.pdf)
sections 4.6.1, 4.6.4 and 4.6.5. A disabled, disengaged, already connected,
16-bit-only or older interface is left alone. The loader checks the entry
offset and all three segment ranges (code at C0000h or higher, data at
90000h or higher, all below 1 MiB) before passing them to the kernel.
The BSP installs consecutive code32/code16/data GDT entries. No real-mode
interrupts are used after handoff. An unclaimed connection is disconnected
and the descriptors cleared after module discovery.

The module negotiates 1.2, reads aggregate power status, drains at most
eight events per poll and rejects ordinary standby/suspend requests. It
requests system off with 5307h, BX=1, CX=3; there is no second ACPI
shutdown attempt. A host model checks failure, unknown status and charge
flags. QEMU with SeaBIOS and `-machine acpi=off` exercises the protected
call, online/no-battery status and shutdown request on a 4 MiB Pentium.
The test does not prove physical power removal. No suspend/resume or
APM 1.0/1.1 compatibility is claimed.

## Laptop input

The built-in i8042 driver starts in relative mode. On non-wheel devices
it checks the Synaptics identify response (query 00, signature 47h,
major version at least 4). Only that signature requests `input/synaptics.ko`.
The module requires the new absolute format and extended capabilities,
sets mode C1h and reads it back before installing its IRQ12 decoder.
Failure restores defaults and enables relative reports. No driver replaces
the keyboard IRQ or the USB pointer path.

The [Synaptics PS/2 guide](https://www.manuallib.com/download/named/01/synaptics-511-000275-01-rev-b-user-manual.pdf)
describes queries, W packets and pass-through in chapters 3-5. The host
model checks taps, two-finger scrolling and three-byte guest packets with
middle-button scrolling. Cursor speed is shared with relative mice.
Right-edge scrolling uses a fixed X threshold. For direct three-byte
devices with a standard resolution reply, the integrated driver checks
the [IBM TrackPoint 4.0](https://cscott.net/Trackpoint%20Specification.pdf)
secondary ID (E1h, 01h followed by 01h-0Ch). It uses the same scroll
accumulator and Settings pointer speed without changing the controller's
force curve or disabling its external mouse. The controller merges reports,
so the middle-button gesture also applies to that mouse. Identification
and scrolling were host-tested, not tested on a physical ThinkPad. No
four-byte guest was validated.

For ALPS, the i8042 driver checks the E6 report and an exact E7 model
signature before requesting `input/alps.ko`. Only non-interleaved v2
GlidePoint `53-02-0a` / `53-02-14` and DualPoint `22-02-14` (Latitude D600)
are selected. The module repeats the check, enables hardware tapping,
requests absolute mode, verifies a six-byte remote report and returns to
stream mode before attaching. The D600 path restores stick routing even
if verification fails. The host model covers relative and pressure-127
stick reports, buttons, tap, right-edge scrolling and failed mode changes.
No physical tests, interleaved packets, separate stick-button quirks or
multitouch. The ambiguous `73-02-64` v3/v4 signature stays relative.
References: [ALPS packet and identification notes](https://docs.kernel.org/input/devices/alps.html),
[model signatures](https://github.com/torvalds/linux/blob/v6.12/drivers/input/mouse/alps.c)
and [NetBSD protocol notes and sequences](https://github.com/NetBSD/src/blob/trunk/sys/dev/pckbport/alps.c).
These are reverse-engineered references, not a public vendor manual.

## Laptop power

The default image loads one `power/acpi.ko` with the
[uACPI interpreter](../third_party/uacpi/README.md) and EC services when a
checksum-valid DSDT or SSDT suggests a battery, lid, thermal zone or panel.
These byte matches only request a probe. The namespace and method results
determine which consumers work. An initialization error resets uACPI;
successful consumers share boot-lifetime node references. Only the BSP
evaluates AML. `power/battery.ko` polls these interfaces every five seconds.

* [Control-method batteries](https://uefi.org/specs/ACPI/6.6/10_Power_Source_and_Power_Meter_Devices.html)
  use PNP0C0A, _STA, _BST and _BIX or _BIF. Up to four packs with the same
  units contribute to the percentage, weighted by last full capacity.
  The namespace walk retains initially empty PNP0C0A bays; `_STA` is
  sampled again before reading each pack. This does not rescan new AML tables.
  ACPI0003 supplies the independent adapter state via _PSR.
* [Embedded controllers](https://uefi.org/specs/ACPI/6.5/12_Embedded_Controller_Interface_Specification.html)
  use the two I/O ports declared by a private PNP0C09. With ACPI0002
  and an ACPI0001 EC-SMB-HC, the fallback reads the default Smart Battery
  at address 0x0b. No charger programming or battery selector switching.
* The driver uses polling without SCI, firmware-wide _INI or global lock
  support. Shared controllers, vendor-specific protocols and methods
  requiring PCI or system port writes may be unavailable.

`ciel_battery_status(&snapshot)` reads a cached `ciel_battery_t`. Check
`packs` for presence and `CIEL_BATTERY_LEVEL` before using the percentage.
An unknown level never counts as zero. After 20 seconds of confirmed
discharge at 5% or less, or firmware critical state, Ciel syncs storage
and attempts S5 using the FADT PM1 ports and _S5. A failed sync defers
shutdown. Power restoration or loss of valid readings cancels it.
Unsaved application edits can be lost.

`python3 tests/qemu/battery_test.py build/ciel.iso` injects an SSDT and
exercises AML, charging, invalid capacity, AC recovery and shutdown.
Physical EC, SBS and laptop power-off behavior need hardware testing.

`acpi-lid.ko` polls one PNP0C0D `_LID` once per second. `acpi-video.ko`
requires one [internal flat panel](https://uefi.org/specs/ACPI/6.6/Apx_B_Video_Extensions.html)
identified by `_ADR` and its parent's `_DOD`. It sorts up to 32 `_BCL`
levels, skipping defaults, duplicates and zero, and requires `_BQC` to
match. **Power** shows a level index, not a percentage. Use `-` and `+`
to request a level. Only Settings can queue `_BCM`; `_BQC` supplies the
next reading. A confirmed open-to-closed transition dims just the panel;
reopening or losing lid status requests the previous level. No global
blanking, display switching, system suspend or vendor Fn events.

`acpi-thermal.ko` samples `_TMP` on up to four
[thermal zones](https://uefi.org/specs/ACPI/6.6/11_Thermal_Management.html)
every five seconds. `CIEL_IOCTL_PANEL_GET` returns a cached `ciel_panel_t`:
temperatures in tenths of kelvin, zero for failed or out-of-range samples
(outside 2000-5000), and independent lid and brightness validity. Power
shows the hottest valid sample. The firmware retains cooling policy. QEMU
tests inject SSDTs, not real EC, lid switches, backlights or thermistors.

Choose a plan in **Settings > Display > Power**, via `settings power`, or
by clicking the battery in the tray. Power saver caps desktop and client
frames at 30 fps, Balanced uses 45 fps on discharge and 60 otherwise, and
Performance allows 60 fps. These are software limits. CPU voltage and
frequency stay under firmware control. A low battery warning appears at
15%. Settings > Taskbar can move the battery into the hidden icons.

**Start saver** and **Display sleep** both measure minutes since the
last keyboard or mouse input. Choose Never to disable either timer or
Plan for the following defaults.

| Plan | Screen saver | Display sleep |
|---|---:|---:|
| Power saver | 1 min | 3 min |
| Balanced | 5 min | 10 min |
| Performance | 10 min | 30 min |

Sleep takes precedence over animation. VirtIO GPU detaches the scanout.
Other adapters receive one black frame and stop desktop updates. Panel
backlight control depends on the hardware. The CPU, storage and network
remain active. The first input restores the desktop without activating
a control. A critical battery warning also wakes it.

Use **Preview** or **Sleep now** to try the effects before applying
settings. On the Power tab use arrows to select a plan, C to switch
between Pipes and the bouncing Ciel logo, P to preview, S to blank,
and 1 or 2 to cycle timers. Enter applies the choices.

## QEMU launcher

These settings apply to [the launcher](../tools/run.sh), not a direct
`qemu-system-i386` invocation. Two presets are provided:

- `make run`: constrained classic PC profile (`MEM=256`, `CPUS=1`, `pentium3`,
  `VRAM=8` MiB, 2D/software).
- `make runhigh`: high-resource host profile (`MEM=4096`, all host CPUs via
  `nproc`, KVM `-cpu max`/`host`, `virtio-vga-gl` with `HOSTMEM=1 GiB` VirGL 3D
  and GTK `gl=on,zoom-to-fit=on`; uses `GDK_BACKEND=x11` on Wayland hosts to
  keep absolute pointer scaling aligned and avoid GL flicker).

Overrides can be combined with either target, for example:
`make run MEM=8 CPUS=2 ACCEL=kvm VGA=virtio` or `CPUS=8 make runhigh`.

| Setting | Behavior |
|---|---|
| `ACCEL=auto` (default) | Try KVM when available, otherwise TCG. `make run` defaults to `-cpu pentium3`; `make runhigh` uses `-cpu max`/`host`. |
| `ACCEL=kvm` | Require KVM and use `-cpu host`. No TCG fallback. |
| `ACCEL=tcg` | Force software CPU emulation, even on a KVM host. |
| `CPUS` | Number of virtual CPUs (`1` in `make run`, all host cores up to `32` in `make runhigh`). Check `CPUs online` in the serial log. |
| `VRAM` / `HOSTMEM` | Video memory (`VRAM=8` MiB in `make run`; `HOSTMEM=1024` MiB VirGL host memory and `VRAM=256` MiB in `make runhigh`). |
| `VGA` | `make run` prefers 2D VirtIO VGA for local windows (or `VGA=std`/`vmware` with 8 MiB VRAM); `make runhigh` uses `VGA=virgl` (`virtio-vga-gl`). |

## Display support

| Adapter or launcher option | Implemented path | Tested scope and limits |
|---|---|---|
| BIOS VBE / `VGA=std` | Firmware framebuffer or Bochs DISPI, CPU uploads and software cursor | QEMU, including XRGB8888 and RGB565 |
| `VGA=virtio` | Batched direct DMA, optional fenced staging, asynchronous flush and hardware cursor | QEMU; 32-bit scanout with linear framebuffer fallback. |
| `-vga none -device virtio-gpu-pci` | Same 32-bit scanout without a VGA aperture | Primary only, fixed boot geometry. Setup failure returns to text; no linear framebuffer on device loss. |
| `VGA=virgl` / `make runhigh` | VirGL 2D texture copies, resize blits, solid fills and **VirGL 3D** hardware rasterizer (`CIEL_IOCTL_GPU3D_SUBMIT`) | QEMU `virtio-vga-gl` with host OpenGL. Drives `libgl.so.1` and 3D demos natively on host GPU; falls back cleanly to software CPU rendering if unavailable. |
| `VGA=vmware` / VMware SVGA II | SVGA II Extended FIFO 2D copies, fills, hardware cursor and **SVGA3D** hardware rasterizer when `CAP_3D \| CAP_EXTENDED_FIFO` are advertised | QEMU SVGA II (2D FIFO + software 3D fallback) and VMware Workstation with 3D enabled (`SVGA3D`). |
| VBoxVGA / VBoxSVGA (`80ee:beef`) | `svga.ko` probes hybrid PCI BAR layout (BAR0 VRAM, BAR1 I/O, BAR2 FIFO) for **SVGA3D** when 3D is enabled; otherwise hands off to `vbva.ko` (DISPI + VBVA dirty rectangles) | VirtualBox 7.2.8; automatically falls back to VBVA/DISPI 2D and software 3D when 3D is disabled. |
| VMSVGA (`15ad:0405`) | SVGA II framebuffer tracking plus **SVGA3D** hardware acceleration when 3D is enabled in VM settings | VirtualBox 7.2.8 (`VMSVGA` + 3D on Linux VM type); falls back to software 3D when disabled. |
| `VGA=qxl` | Primary QXL VGA aperture with DISPI mode changes | QEMU with SPICE; no native QXL drawing commands or secondary adapters |
| ATI Rage 128 Pro PF `1002:5046`, Radeon RV100 QY `1002:5159` | `rage128.ko` and `radeon.ko` add local fills and overlapping copies to a linear 32-bit VBE mode | Revision 00 only; no mode setting, hardware cursor or 3D. Not a claim about other R100/R200 boards |
| Intel GMA 950, Intel HD, other AMD Radeon | BIOS VBE only if the firmware provides a compatible mode | No native drivers or physical GPU validation |

ATI acceleration requires BAR0 to match the validated firmware framebuffer,
a separate 16 KiB register window at BAR2, zero scanout offset, matching
CRTC dimensions and a 64-byte-aligned stride. The probe restores its test
pixels before handing control back. The two modules use different pitch
units, FIFO status and cache flush registers. They poll without interrupts
or system DMA. A timeout disables further blits and requests a full repaint
from the RAM copy; it does not attempt a GPU or clock reset. See the
[Rage 128 register reference](https://bitsavers.org/components/ati/Rage_128/Rage_128_Reg_Ref_Guide.pdf),
[Radeon register definitions](https://github.com/torvalds/linux/blob/v6.12/include/video/radeon.h)
and [QEMU 9.2.4 blitter](https://github.com/qemu/qemu/blob/v9.2.4/hw/display/ati_2d.c).

See [display selection and recovery](live.md#display-selection) and
[PC device coverage](live.md#pc-device-coverage) for storage, USB, audio,
networking and VM configuration. Emulated device tests do not establish
compatibility with every physical PC.

## Verification

Build with `make -j16` and run QEMU tests one at a time (QMP port `4455`).
The [benchmark guide](programs.md#test-a-change) lists dependencies and
explains the difference between guest presentations and visible updates.

| Check | Command |
|---|---|
| Pentium without APIC, Pentium III, low RAM and mode switching | `make check` |
| RAM deltas, PCI revisions, BARs and selected modules | `python3 tests/qemu/hardware_memory.py build/ciel.iso --catalog` |
| Native SATA task files and PCI Ethernet DMA failure models | `make test` |
| IDE, AHCI, SDHCI, VirtIO and USB storage, HID and full-speed hubs | `make -j16 storage-test` (disposable media) |
| UHCI stereo PCM, removal and a replacement speaker | `python3 tests/qemu/usb_audio_test.py build/ciel-test.iso` |
| ATI `rage128p` and `rv100`, 8 MiB, firmware mode, visible window movement and editor pixels | `python3 tests/qemu/ati_test.py build/ciel.iso build/ciel.elf` (Pillow) |
| Idle timer interrupts and wakeup, PS/2 vs USB | `python3 tests/qemu/idle_test.py` (TCG) or add `--accel kvm` |
| Visible drag cadence and actual accelerator | `MEM=8 CPUS=2 python3 tests/qemu/drag_display.py` |
| VirGL moves, scaled Settings pixels, upload volume and solid editor pixels | `MEM=16 VGA=virgl python3 tests/qemu/drag_display.py` |
| VBoxVGA, VBoxSVGA and VMSVGA | `python3 tests/vbox_display.py` on a [VirtualBox host](live.md#virtualbox) |

When changing a capability, update its detection conditions, fallback and
verification here. Keep unimplemented work in the [roadmap](../TODO.md).
