# Ciel

Ciel is a desktop operating system for 32-bit x86 PCs. The same live CD
boots to a text console with 4 MiB of RAM or a graphical desktop with
8 MiB in QEMU.

[Build and run](#build-and-run) | [User guide](docs/guide.md) | [Hardware](docs/hardware.md) | [Architecture](ARCHITECTURE.md) | [SDK](docs/programs.md)

![Ciel 1.1.0 desktop with File Explorer showing installed apps, a compact Settings panel, About Ciel and the Start menu open to System Tools.](docs/desktop.png)

## Build and run

On Linux, install GNU Make, GCC with 32-bit `libgcc`, Clang, Binutils
with `i386pep` linker support, NASM,
Python 3.11 or newer, `xorriso` and QEMU for x86. See the
[Fedora package list](docs/guide.md#boot).

```sh
make -j"$(nproc)"
qemu-system-i386 -m 16 -vga std -boot d -cdrom build/ciel.iso
```

Press **Enter** for the desktop or select **Text console** with the arrow
keys. **Esc** stops the three-second timer. Keep the ISO attached: Ciel
reads programs, libraries and assets from the CD as it needs them.
At **Log in**, use `sammy` with the public demo password `1234`.

On the desktop, **Ctrl+Alt+T** opens Terminal, **Ctrl+Alt+F** opens Files
and **F12** opens the start menu.

The [QEMU launcher](tools/run.sh) also sets up audio, networking, a USB
disk and a serial log at `build/ciel-serial.log`. Install `qemu-img` and
`dosfstools` for the disk image. The default audio backend is PipeWire.

```sh
make run              # Classic constrained PC profile (256 MiB, 1 core, 8 MiB VRAM)
make run MEM=8        # Low-memory 8 MiB desktop test
make runhigh          # High-resource profile (4 GiB, all host cores, VirGL 3D)
make run ACCEL=kvm CPUS=2  # Require KVM and expose the host CPU
make run VGA=std      # Original VGA / DISPI path
make run-serial MEM=4
```

`make run` uses a constrained single-core classic PC profile (256 MiB RAM,
Pentium III, 8 MiB VRAM, 2D/software) so low-end behavior stays easy to test,
while `make runhigh` enables 4 GiB RAM, all host CPU cores with KVM, and
`virtio-vga-gl` with 1 GiB VirGL 3D host memory. Ciel detects AVX2 or SSE2 for
graphics, ERMS for bulk memory operations, SMP cores for parallel Ring-3
scheduling, and optional hardware 3D acceleration (`VirGL 3D` in QEMU or
`SVGA3D` in VMware and VirtualBox) with automatic software fallback. Neither
SIMD extensions nor a 3D GPU are required.
See the [hardware and acceleration matrix](docs/hardware.md) for CPU
requirements, driver support and how to check which paths are active.

The Live ISO boots from CD or a raw USB image with BIOS or
[x64 UEFI](docs/live.md#uefi-boot) (GOP, Secure Boot off). The UEFI loader
starts the desktop directly; the menu is specific to BIOS.
[Device support](docs/live.md#pc-device-coverage) lists the emulated
hardware tested so far.

### Memory profiles

The kernel sizes its caches from the memory **remaining after device
initialization**. Display selection uses the monitor's preferred timing,
the modes offered by the adapter and the available RAM and VRAM. With
QEMU reporting a 1920x1080 monitor, Ciel selects 800x600 at 8 MiB,
1280x720 at 16 MiB and 1920x1080 at 64 MiB.

| Free memory | Profile | Disk cache limit | Window cache |
|---|---|---:|---|
| Below 8 MiB | Compact | 8 sectors | Off |
| 8 to under 24 MiB | Standard | 32 sectors | On demand |
| 24 MiB or more | Expanded | 128 sectors | On demand |

The optional window cache does not apply to widget surfaces or terminals.
Their retained tiles or text cells are already sufficient to redraw them.

## Shell

The text console and Terminal run the same shell. A desktop application
can publish a command through its manifest. For example, `edit` starts
the same executable as **Text Editor** in the start menu:

```console
sammy@ciel:~$ which edit
/apps/editor.app/main.elf
sammy@ciel:~$ ls /apps/editor.app
main.elf  manifest
```

Run `help` for the command list, or see the [shell reference](docs/guide.md#shell)
for pipelines, redirection and job control.
`curl` and `wget` support [verified HTTPS](docs/guide.md#network-tools)
with TLS 1.3 or 1.2 (1.2 only on minimal), using
[RDSEED, RDRAND, VirtIO-RNG or TPM 2.0](docs/hardware.md#cpu-and-platform).

## Storage

**The live session is temporary.** Sign in as `sammy`. With `e2fsprogs`,
`make run` creates a private 128 MiB EXT2 disk so downloads in your home
can exceed guest RAM. It is discarded when QEMU exits. Boot the standard
ISO directly or use `make run DATA=ram` for a RAM-only home.
To boot without the CD, [Ciel Installer and Updater](docs/guide.md#install-and-update-ciel)
create and maintain a small Boot partition and one partition for both
Ciel and your files (EXT2, EXT4, FAT16/32, exFAT or Ciel-managed NTFS).
**Installation erases
the target disk.** Choose your keyboard and create your administrator
on the first boot from that disk. No Live account is installed.

To keep files between sessions, [create a persistent
profile](docs/guide.md#storage) on a separate EXT2 or journaled EXT4 image. The CD still
boots the system.

Each account has a private home under `/users`. Files in `/shared` are
available to all accounts on the image. Passwords control sign-in;
the volume is not encrypted.

## Development

Ciel has its own BIOS and UEFI loaders, kernel and ELF32 runtime. Applications,
the desktop compositor and the window manager (`/system/bin/desktop.elf`) run
in ring 3 in separate address spaces and schedule across available SMP cores.
See the [source map](ARCHITECTURE.md#3-repository-layout) and
[application guide](docs/programs.md) for the code layout and build rules.

To port C source, build the [SDK sysroot](docs/programs.md#sdk-wrapper)
and recompile against Ciel's `libc` and `libm`. This is a subset of C and
POSIX interfaces, not a Linux binary runtime. The optional
[zlib](tests/qemu/zlib_port_test.py) and [Lua](tests/qemu/lua_port_test.py)
tests run unmodified upstream code on a Pentium with 8 MiB of RAM.

```sh
make sdk
sdk/i686-ciel-gcc main.c -o main.elf -pthread -lm
```

```sh
make test          # Host tests
make check         # Host tests and QEMU integration tests
make storage-test  # Disposable disk images and USB devices
make uefi-test     # x64 OVMF: CD, USB, installation and update
```

Run the [QEMU suites](docs/guide.md#testing) one at a time. They share port `4455`. The account
tests need `e2fsprogs`, the local HTTPS test needs `openssl`, and storage
tests also need `dosfstools`, `mtools`, `exfatprogs` and `genisoimage`.
Install the `ntfs-3g` tools for the NTFS interoperability tests and
`swtpm` for the optional
TPM FIFO and CRB integration tests; each uses a disposable software TPM.
See [boot diagnostics](docs/live.md), [build profiles](docs/live.md#profiles)
and the [roadmap](TODO.md).

## Credits

The desktop uses [Crystal SVG icons](resources/icons/NOTICE) by Everaldo.com
Design Studio and the KDE Artists. The [bitmap font](resources/font8x16.c)
derives from Liberation Mono. Media decoders use [stb_image](third_party/stb/),
[stb_vorbis](third_party/stb_vorbis/), [simplewebp](third_party/simplewebp/),
[minimp3](third_party/minimp3/), [TJpgDec](third_party/tjpgd/) and
[dr_flac](third_party/dr_libs/dr_flac.h). Cryptography and TLS use
[BearSSL](third_party/bearssl/), [Monocypher](third_party/monocypher/),
[SHA-Intrinsics](third_party/sha-intrinsics/)
and [Mbed TLS](third_party/mbedtls/). The exFAT driver and formatter use
[FatFs R0.16](third_party/fatfs/) by ChaN. The math library includes
double-precision routines from [musl](third_party/musl/). Formatted output
uses [nanoprintf 0.6.0](third_party/nanoprintf/nanoprintf.h).
