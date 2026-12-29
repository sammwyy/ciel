# Ciel TODO

Technical backlog for turning Ciel into a kernel with a userspace,
a text-mode base system and an optional
desktop process. The target design is described in
[ARCHITECTURE.md](ARCHITECTURE.md).

Phases are ordered by dependency. Phase 0 can be done on the current code
base without architectural change. Items marked **(decision)** need a choice
before the dependent work starts.

---

## Remaining boundaries

See [the source tree](ARCHITECTURE.md#3-repository-layout) for current
locations. The shell runs in ring 3. The desktop compositor still executes
in ring 0 and its migration requires runtime changes.

| Component | Goal | Prerequisite |
|-----------|------|--------------|
| `kernel/lib/printf.c` and `kernel/fs/path.c` | Provide userspace equivalents in `libraries/libc/` | Public C interfaces |
| `kernel/gfx/` | Retain a minimal console renderer | Framebuffer device and desktop process |
| `desktop/` | Run as a compositor process | Display handoff, input devices and IPC |
| `libraries/libimage/decoders/` and `libraries/codecs/` | Port more formats to ring 3 | Userspace allocation and file interfaces |
| `resources/icons/atlas.bin` | image files in the root filesystem | Phase 3: desktop loads icons at runtime |
| `kernel/drivers/video/vga_text.c` console logic | `kernel/tty/` | Phase 2: TTY core and console driver interface exist |
| Bitmap allocator part of `kernel/arch/x86/pmm.c` | `kernel/mm/` | Phase 1: PMM split (needs code change, not a plain move) |
| Public error codes and shared structs (new files) | `sdk/include/uapi/ciel/` | Once the existing syscall numbers need structured results |

---

## Phase 0 - Fixes on the current code base

### Retired native app path

- [x] Remove the fixed-address app loader, `app_main()` call, and the
      `parse_manifest()` optimization exception from the kernel boot path.
- [x] Archive the native applications and ABI under `legacy-native-apps`,
      remove their sources and build rules, and release the fixed-slot arena.
- [x] Replace `app_entry_t.launch` callbacks in the desktop registry with
      executable paths. Start menu selections use `process_spawn()` and
      share the ring-3 ELF validation and address-space setup with `run`.
- [x] Add a bounded window-handle/text-cell/event ABI. Port Terminal,
      Explorer, Editor, Calculator, System Information, Control Panel and
      About to ELF32 ring-3 clients using libc.
- [x] Add process-owned XRGB8888 window surfaces with copied bounded tiles,
      client pixel geometry, and a system semantic color palette. Provide a
      ring-3 widget library with responsive row/column layouts, fields,
      selectable lists, buttons, action callbacks and subscribed signals.
      Port Calculator, About and Explorer and verify rendering, resize,
      invalid pointers and low RAM in QEMU at 8/16 MiB.
- [x] Restore the former visual layouts in userspace: generated bitmap icons,
      Explorer's toolbar/path/tree/details, Calculator's display/keypad,
      Editor's toolbar/document/status, About's gradient, System Information's
      metrics, Control Panel's sidebar/cards, Image Viewer's fitted canvas
      and Media Player's visualizer/transport. Scale initial surfaces to the
      8/16 MiB budget without enabling old ring-0 callbacks.
- [x] Port the former apps' primary actions behind validated userspace APIs:
      Explorer history, file creation, copy/cut/paste, no-overwrite rename,
      same-window drag and confirmed delete; Editor selection, shared text
      clipboard, bounded undo/redo and save; Control Panel's IPv4, audio,
      wallpaper, display and keyboard actions; Media Player's WAV playlist,
      seek, transport and volume. Exercise actions and invalid pointers
      at 8/16 MiB in QEMU.
- [ ] Finish the remaining visual/input work: cross-window drag/drop,
      accessible focus, general Unicode text editing and scalable
      rendering. Add authorization for other global settings changes.
- [x] Allow Settings to select session palettes and notify open libui views.
- [x] Share the active palette across desktop decorations, shell menus,
      taskbar, Terminal, widgets and application controls.
- [ ] Move DHCP/DNS/ping requests from blocking settings ioctls to a
      process-scoped asynchronous service; retain pointer validation,
      bounded requests and a responsive kernel loop on network timeouts.
- [x] Add copied pixel surfaces (320x192 maximum, allocated per client)
      and a ring-3 BMP decoder for Image Viewer, including an 8 MiB GUI test.
- [x] Provide a process-owned stereo PCM device with validated, copied
      buffers and cleanup on exit; port Media Player with userspace PCM WAV
      decoding and GUI timer events, including an 8 MiB test.
- [x] Extend raw PCM userspace playback to interleaved U8/S16 mono/stereo
      at 8–48 kHz. Validate/copy up to 256 frames per write; convert input
      to stereo S16 and block `pcm_wait` callers without stopping the TTY.
      Verify all four formats at 8 and 16 MiB.
- [x] Build BMP/WAV decoders as ELF32 shared objects, load them through
      bounded `DT_NEEDED`/eager relocation or `dlopen`/`dlsym`, share
      read-only physical code pages and keep per-process writable data.
      Verify 8/16 MiB boots, page protection and fault recovery.
- [x] Follow bounded library `DT_NEEDED` chains and apply
      `R_386_RELATIVE`, `R_386_32`, `R_386_GLOB_DAT` and `R_386_JUMP_SLOT`
      to private writable pages. Verify a PIC library with initialized
      pointers and another library importing both code and mutable data;
      reject invalid relocation targets and missing dependencies in QEMU.
- [x] Execute bounded `DT_INIT`/`DT_INIT_ARRAY` constructors from Ciel
      `crt0` or `dlopen` in ring 3, after relocating dependencies, with
      malformed initializer rejection and 8/16 MiB tests.
- [x] Resolve ELF32 symbols with either bounded SysV `DT_HASH` or GNU
      `DT_GNU_HASH`; test GNU-only shared objects and executables and reject
      malformed GNU hash tables without a kernel fault.
- [x] Implement per-process `dlclose` with direct-open counts and dependency
      reachability. Free private library pages after the last reference;
      keep executable `DT_NEEDED` roots mapped and allow reopening with
      fresh writable state and ring-3 constructors.
- [x] Run validated `DT_FINI`/`DT_FINI_ARRAY` callbacks in ring 3 on clean
      exit or before `dlclose` unmaps a library. Skip unsafe cleanup after
      faults or kill; test library cleanup at 8/16 MiB.
- [x] Allocate bounded i386 initial-exec `PT_TLS` per process, preserve `%gs`
      through traps and preemption, apply local `R_386_TLS_TPOFF`, and return
      process-local addresses through `dlsym`; test 8/16 MiB and malformed
      TLS rejection.
- [x] Add global-dynamic i386 TLS: resolve `R_386_TLS_DTPMOD32` and
      `R_386_TLS_DTPOFF32` across `.so` dependencies and run
      `___tls_get_addr` in ring 3 through `libcielrt.so`. Verify malformed
      imports and isolated TLS at 8/16 MiB.
- [x] Validate bounded `DT_VERSYM`, `DT_VERDEF` and `DT_VERNEED` tables.
      Resolve executable and library imports by required version, expose
      `dlvsym`, and reject missing versions or malformed records in QEMU.
- [x] Replace 64 KiB shared-object regions with page-aligned virtual
      allocations sized to ELF load segments. Share read-only pages and
      keep private data while rejecting layouts that exceed user space;
      exercise a library larger than 64 KiB at 8/16 MiB.
- [x] Initialize DSO TLS from ELF templates per worker and resolve TLS symbols per thread.
- [ ] Extend the dynamic ABI with weak-version fallbacks, eviction of globally cached read-only pages
      and more flexible address-space allocation. Reject unsupported ELF
      metadata instead of skipping it.
- [x] Target source ports with Ciel libc and libm, not glibc compatibility
      or unmodified Linux/i386 executables.
- [ ] Support the executable-side loader ABI needed by larger programs:
      `PT_INTERP`, position-independent executables, relocated executable
      data, remaining safe i386 relocation types, weak symbols, symbol
      scope/interposition and validated RELRO. Keep application loaders
      and constructors in ring 3.
- [x] Demand-page private file views and sparse named shared memory.
- [x] Add coherent writable shared file pages, writeback and msync.
- [x] Reclaim cold shared file pages under memory pressure.
- [x] Reclaim clean private file pages and optionally compress cold anonymous pages.
- [x] Share private reads until first write, enforce inherited mapping budgets and pack low-color pages.
- [x] Bound user pages, page tables, kernel stacks and window storage under inherited process ceilings.
- [x] Provide an optional static i586 C++ runtime with SjLj exceptions.
- [x] Ship header-only C++ containers, strings and algorithms in the optional SDK.
- [x] Add AVL-backed map and set plus unique_ptr for objects and arrays.
- [x] Add shared and weak ownership and unordered_map to the compact SDK.
- [ ] Extend C++ RTTI, exception matching, allocators and streams.
- [x] Demand-page immutable ISO executable text, including dynamic SDK programs,
      and evict cold idle libraries first when exceeding the cache budget.
- [ ] Measure larger source ports against the 4–16 MiB boot targets.
      Page in active shared library code on demand; currently only idle
      images can be evicted from the 32-slot library cache.
- [x] Bridge a Terminal's child stdin/stdout through bounded queues and
      process-scoped events. Block full writers, wake them when drained,
      report child exit, and allow a parent to kill its own child with Ctrl+C.
- [x] Load PNG/JPEG/WebP and Ogg/Vorbis, MP3 and native FLAC decoders in userspace.
- [x] Link WAV, MP3, Vorbis and FLAC directly through one SDK decoder contract.
- [x] Stream embedded audio tags and covers into Music Player, including large JPEG thumbnails.
- [x] Fit baseline JPEG tiles and filtered PNG scanlines directly into bounded outputs.
- [x] Show duration and remaining time and seek in MP3 and FLAC files.
- [x] Seek Vorbis files by granule position and accelerate cold jumps in CBR Info MP3s.
- [x] Load local M3U, M3U8 and PLS playlists, persist favorites and scan folders in batches.
- [x] Share three-band PCM equalization and ReplayGain track tag handling.
- [x] Select ReplayGain track or album gain and cap it using tagged peaks.
- [x] Restore the music library, folders, paused state and PCM position.
- [x] Page music metadata through a bounded cache and persist the index on disk.
- [ ] Add Internet radio.
- [ ] Add Opus, AAC/M4A, MIDI and tracker module providers.
- [ ] Improve first seeks in unindexed VBR tracks and video thumbnails.
- [ ] Add heap canaries / redzones and a `heap_check()` callable from the
      self-test and from the panic path (`kernel/mm/heap.c`).
- [ ] Add stack guard words to thread stacks and check them on context switch
      (`kernel/sched/thread.c`).

### Application loader and ABI

- [x] Package explicitly listed ELF32 programs, manifests, libraries and
      sample media. Exclude old build artifacts from the initrd and ISO.
- [x] Verify that the kernel contains no native app ABI or media decoders.

### Low-memory i386 boot

The target is a usable text or graphical session on i386 PCs with 4-16 MiB
of physical RAM. The minimum CPU target is Pentium with CPUID, PSE and
x87. The [hardware matrix](docs/hardware.md) tracks active CPU paths,
driver fallbacks and the environments tested.

- [x] Retire the fixed native-app arena and its physical-memory reservation.
      The 8 MiB GUI now has room for the executable archive and a back buffer
      without loading any ring-0 app code.
- [x] Place the initrd deterministically immediately after the kernel; the
      BIOS loader does not drop the module under memory pressure.
- [x] Grow heap in 256 KiB minimum arenas rather than reserving 4 MiB at
      initialization; allow a 16 MiB machine to boot the full desktop.
- [x] Replace GRUB/Multiboot2 with a Ciel El Torito BIOS loader. At 4 MiB
      it omits the executable initrd, enters the kernel in protected mode
      and boots the TTY. The previous GRUB2 relocator failed before handoff.
- [x] Implement BIOS disk boot for raw Live media and installations with
      minimal Boot, one EXT or FAT system and home volume, MBR/GPT and
      first-boot keyboard and administrator setup in graphical and text sessions.
- [x] Add an alternative firmware loader for x64 UEFI PCs. Keep both loaders
      behind the same `boot_info_t` and report GOP framebuffer geometry.
- [ ] Harden the BIOS loader for real hardware: E820 failure handling,
      verify ACPI RSDP before use, A20 activation fallback, EDD/ATAPI
      compatibility, disk read errors and a memory bound for every
      kernel/initrd write. QEMU exercises only one BIOS implementation.
- [x] Avoid loading native graphical apps during text-only boot. The
      initrd imports only ring-3 programs and the desktop launcher reads
      their metadata without executing them at boot.
- [x] Exercise the 8 MiB desktop and ring-3 start-menu launch in QEMU.
- [ ] Set a minimum usable GUI resolution and memory budget per app. The
      desktop back buffer needs 3 MiB at 1024x768x32 or 1.2 MiB at
      640x480x32, before any window cache or decoded image.
- [x] Detect graphics allocation or driver failure and remain in text
      mode instead of panicking; text mode works without DISPI.
- [x] Rank BIOS modes by monitor preference, RAM and VRAM, and retain
      at least 3 MiB after the desktop back buffer.
- [ ] Test small-screen layouts and resizing on high-resolution desktops.
- [x] Bind userspace ELF files in ramfs to the reserved initrd instead of
      copying them into a second heap buffer. On write, allocate a private
      copy.
- [x] Limit window memory across generations and shed optional compositor copies under pressure.
- [x] Remove the SSE2 requirement from kernel and SDK. Test x87 and SSE
      state switching with QEMU Pentium and Pentium III models.
- [ ] Test the BIOS, x87, PIC and VBE paths on physical pre-SSE2 PCs.
- [ ] Ensure FAT/ramfs and the app loader degrade gracefully under OOM;
      track kernel, ramfs, processes, heap and framebuffer usage separately.
- [x] Add QEMU tests for 8 and 16 MiB, and for a non-DISPI VGA adapter.
- [x] Check 8 MiB graphical boot, window isolation and console backpressure.
- [x] Add a 4 MiB text console boot test under QEMU.
- [ ] Extend
      low-memory testing to file editing, image decode and multiple windows.

### Build

- [x] Use one dependency graph for the kernel, SDK, libraries, programs
      and initrd, with separate kernel and userspace compiler flags.
- [ ] `HOST_BIN` is rebuilt as one compile of all sources; split into objects.
- [ ] `distclean` is an alias of `clean`.
- [x] Generate `build/compile_commands.json` from the target and host builds.

### Repository hygiene

- [ ] Add a `LICENSE` file at the repository root.
- [ ] Add CI: `make test`, `make check`, `make verify-reproducible`.
- [x] Move the shell, filesystem, storage and test instructions to the
      [user guide](docs/guide.md). Keep the README focused on first boot.
- [x] Keep `sammy` as a Live seed only. Provision authenticated personal
      profiles offline or at first boot and expose identity and paths through libciel.
- [ ] Add session teardown, password rotation and account maintenance on
      the target. Keep credentials out of command arguments and ring 3.
- [ ] `.gitignore` is missing a trailing newline; `tools/__pycache__` exists
      in the tree on disk.

---

## Phase 1 - Kernel foundations

### Target and toolchain

- [x] Target 32-bit x86 PCs. The 64-bit PC port is deferred.
- [ ] Build with a cross-compiler targeting i586
      instead of host `gcc -m32`; scripts go in
      `toolchain/`. `CC`/`LD` are hard-coded to `gcc`/`ld` in both Makefiles.
- [x] Use Ciel's own BIOS El Torito loader and a versionable `boot_info_t`
      handoff. The x64 UEFI loader uses the same handoff.

### Scheduler independent of the desktop

- [x] The text console runs without starting graphics; kernel services no
      longer depend on its input loop (`kernel/sched/loop.c`).
- [x] Commit the state of the worker that actually returns to the scheduler
      after PIT preemption, not the worker originally dispatched. The
      boot-menu kernel self-test exercises this transition.
- [x] Add a kernel-owned scheduler/idle loop on the boot processor, with
      bounded service polling and an optional TTY/desktop tick. The boot-menu
      self-test runs a worker through the loop without either UI.
- [x] Remove native ring-0 application code from the boot image and runtime.
- [ ] Move blocking trusted kernel UI work out of the loop.
- [x] Move `kernel/core/thread.c` and `sync.c` to `kernel/sched/`.
- [ ] Replace the `thread_run(budget)` pull model with per-CPU run queues and
      preemptive switching on every CPU.
- [ ] Remove `THREAD_MAX` = 32; allocate thread control blocks dynamically.
- [ ] Remove `thread_spawn_pinned()` once `kernel/fs` and `kernel/net` have
      real locking (below).

### Virtual memory

- [ ] Replace the 4 GiB identity map with a kernel mapped in the higher half
      and unmapped low memory, so null and wild pointers fault.
- [ ] Virtual memory manager: address-space object, map/unmap/protect,
      page-fault handler, kernel virtual allocator for MMIO and stacks.
- [ ] Guard pages under kernel stacks.
- [ ] Split `kernel/arch/x86/pmm.c`: the bitmap frame allocator is
      architecture-independent and belongs in `kernel/mm/`; only memory-map
      discovery is arch-specific.
- [ ] `kernel/mm/dma.c`: stop assuming physical == virtual.
- [ ] Framebuffer, LAPIC, PCI BARs: map through the VMM instead of relying on
      the identity map.

### Interrupts and time

- [ ] IOAPIC support; the kernel routes device IRQs through the 8259 PIC
      while running multiple CPUs.
- [x] BSP LAPIC calibration, idle one-shots, UHCI completion IRQs and XSAVE/AVX2.
- [ ] AP scheduling timers and EHCI/xHCI completion IRQs.
- [ ] HPET or TSC-based monotonic clock.

### PC platform boundaries

State today: only `kernel/arch/x86` exists. `kernel/fs`, `kernel/net`
protocols, `kernel/mm/heap.c`, `system/shell` and `kernel/lib` are portable C.
Keep CPU, firmware and device details out of higher layers.

- [x] Replace `sti; hlt` in the desktop, TTY, network waits and timer sleep
      with `arch_idle()`, implemented by `kernel/arch/x86/cpu.c`.
- [x] Move x86 platform, port I/O, ACPI and LAPIC headers to
      `kernel/arch/x86/include/arch/`.
- [ ] Keep x86-specific `regs_t`, PIC IRQ numbers and CPUID details out
      of generic code. Moving headers did not abstract those contracts.
- [ ] Add an MMIO accessor API (`mmio_read32` etc.) for portable drivers.
- [ ] Separate drivers that call `inb`/`outb` directly from MMIO drivers.
  - PC-only by nature, stay x86-only: `char/serial.c` (COM1 ports),
    `video/vga_text.c`, `input/keyboard.c`, `input/mouse.c` (i8042),
    `audio/speaker.c`, `block/ata.c` (legacy ISA ports).
  - Portable devices with x86-only access code, to fix: `bus/pci.c`
    (config space via ports 0xCF8/0xCFC; add ECAM), `block/virtio_blk.c`
    (legacy I/O-port transport; add virtio-mmio / modern PCI),
    `usb/uhci.c` and `audio/audio.c` (I/O BARs; go through a BAR accessor
    that handles both I/O and memory BARs).
- [ ] `kernel/sched/thread.c` includes `<arch/platform.h>` and manipulates `regs_t`
      frames; isolate behind `arch_thread_init_frame()`. FPU save/restore
      already goes through the x86 CPU implementation.
- [ ] Interrupt controller abstraction (8259/IOAPIC) and timer selection
      (PIT/LAPIC).
- [x] `kmain()`, PMM and SMP consume size- and version-checked `boot_info_t`
      (memory map, command line, initrd and ACPI RSDP) instead of
      Multiboot2 tags.
- [x] Add a validated optional firmware framebuffer to the versioned handoff.
- [x] Move platform setup into `arch_early_init()` and run hardware setup
      through explicit boot phases.
- [x] Register early console and diagnostic output before heap setup.
- [ ] Word-size and endianness audit: `uint32_t` used for addresses and
      sizes (`pmm`, `elf.c` is ELF32/EM_386 only, DMA, framebuffer BARs).
- [ ] Generalize the BIOS image builder, `-m32` and `elf_i386` flags,
      and the QEMU binary and machine in `tools/run.sh` for new targets.
- [x] Separate the architecture-specific kernel and SDK linker scripts,
      startup in `sdk/crt/<ARCH>/` and stubs in `libraries/libciel/arch/<ARCH>/`.

### Port: x86_64 (deferred)

Not scheduled. Kept as a reference list for when it is picked up; i386
remains supported alongside it. Both current targets are 32-bit, so the
syscall ABI and libc will be designed 32-bit first - avoid baking
`sizeof(long) == 4` or 32-bit pointers into `uapi` structs (use fixed-width
types) so a 64-bit port stays possible.

- [ ] Directory split: `kernel/arch/x86/` shared code (PIC, PIT, RTC, LAPIC,
      ACPI, CPUID) versus per-mode code (`boot.S`, `context.S`, `isr.S`,
      `trampoline.S`, `gdt.c`, `idt.c`, `paging.c`). Either
      `arch/x86/{32,64}/` or `arch/i386` + `arch/x86_64` + `arch/x86-common`.
- [ ] Boot: the Ciel BIOS loader enters in 32-bit protected mode; add the long-mode
      transition in the boot stub (enable PAE, set `EFER.LME`, load a 64-bit
      GDT, far jump), or switch to a bootloader that enters in long mode
      (Limine) **(decision)**.
- [ ] 4-level paging; replace the 4 MiB PSE identity map
      (`kernel/arch/x86/paging.c`).
- [ ] 64-bit GDT, TSS with IST stacks, 16-byte IDT gates.
- [ ] Rewrite `isr.S` and `context.S` for the 64-bit register set and
      interrupt frame; rewrite `regs_t`.
- [ ] AP trampoline (`trampoline.S`): add the long-mode step.
- [ ] Compiler flags: `-m64 -mcmodel=kernel -mno-red-zone`, `elf_x86_64`;
      SSE is baseline on x86_64, so revisit `-mgeneral-regs-only` and the
      per-directory `CODEC_CFLAGS`.
- [ ] ELF64 / `EM_X86_64` support in `kernel/proc/elf.c`.
- [ ] `uint32_t` addresses and sizes: `pmm.c`, `dma.c`, PCI BARs (64-bit
      BARs), framebuffer address, `mb_tag_module_t` handling, memory above
      4 GiB in the PMM.
- [ ] `sdk/linker/`, `sdk/programs.mk`: 64-bit link and flags.
- [ ] `tools/run.sh` and `tests/qemu/qemu_test.py`: `qemu-system-x86_64`.
- [ ] Syscall entry via `syscall`/`sysret` (Phase 2).

### Locking

- [ ] `kernel/fs`: the node tree is protected only by `irq_save()`. Add
      per-node or per-mount locks.
- [ ] `kernel/net`: same; add locking to the stack and the e1000 driver.
- [ ] `kernel/gfx` and the desktop state are unlocked and boot-processor only.
- [ ] Add a lock-order document and debug-build lock-order checking.

### Driver model

- [x] Move drivers from `kernel/dev/x86/` to `kernel/drivers/<class>/`.
- [x] Per-architecture driver selection: `kernel/arch/<ARCH>/drivers.mk`
      lists the files under `kernel/drivers/` that the target builds.
- [x] Register built-ins through linker initcalls instead of naming drivers
      in `kmain()`. Keep module registration and late fallback binding.
- [x] Publish physical disks through `block_device_register()` and perform
      discovery once in the storage layer before selecting the root.
- [x] Raise registry limits to 160 drivers and 256 devices; allocate stable slots in chunks.
- [x] Add ISA, APM, ACPI, PS/2 and PnP buses; select USB class modules through host capabilities.
- [x] Keep private register maps and transport headers next to their drivers.
- [x] Graphics: DISPI, EDID and BIOS VBE in XRGB8888 and RGB565.
- [x] Live mode selection in Settings with DISPI and VMware SVGA II.
- [x] VirtIO VGA 2D scanout, hardware cursor and optional VirGL texture copies.
- [x] Parallel tile decode/scale, wallpaper stripes, VirGL resize blits and small fenced 2D uploads.
- [x] Fill solid tile interiors with a one-pixel VirGL transfer and texture blit.
- [ ] Parallel tile compression, larger overlapping transfers, resident window textures and shader blending.
- [x] VirtualBox VBVA damage notifications and primary QXL VGA mode changes.
- [x] Storage: AHCI SATA disks and ATAPI optical boot, with legacy ATA PIO.
- [x] USB: boot HID and BOT on UHCI, OHCI, high-speed EHCI and xHCI root ports.
- [x] Intel HDA analog playback and RTL8139 DHCP on QEMU.
- [x] PCnet and Intel 82545EM networking, AudioPCI ES1370/1371 playback.
- [ ] Validate VMware HD Audio and virtual NIC selection on Workstation.
      Keep VMware ES1371 disabled until the DAC2/reset hang is resolved.
- [x] Basic RTL8168/8169 support with host-tested descriptor handling.
- [ ] Validate physical PCs, especially Realtek gigabit PHY revisions,
      HDA codec routing, EHCI companions and padded BIOS scanlines.

### PC driver roadmap

#### P2 - Next priorities

- [x] UEFI GOP: pass the firmware framebuffer to the console and desktop
      through the same `boot_info_t` used by the BIOS loader.
- [ ] VirtIO Net: add a virtual NIC using the existing Ethernet backend.
- [ ] NVMe: expose PCIe SSD namespaces as block devices with read, write
      and flush support.
- [x] PCI SDHCI: expose SD v2 cards through PIO and poll for card changes.
- [ ] Validate physical SDHC/SDXC insertion, write protection and removal during I/O.
- [x] USB Audio: synchronous UAC1 stereo playback on UHCI.
- [ ] Support feedback endpoints and other isochronous host schedules.
- [x] Enumerate and replace downstream devices on full-speed UHCI/OHCI hubs.
- [ ] Add EHCI split transactions and xHCI hub routing.

#### P3 - Longer-term work

- [ ] Wi-Fi: validate RTL8821CE firmware startup, board calibration, regulatory
      limits, association and DHCP on physical hardware. The first PCIe driver
      and station have simulated tests only.
- [x] Accelerate firmware-mode copies and fills on Rage 128 Pro PF and RV100 QY.
- [ ] Extend native graphics, network, audio and expansion support beyond
      the [tested hardware matrix](docs/hardware-catalog.md#missing-paths).
- [ ] Bluetooth: add a controller transport and protocol stack.

#### Not yet prioritized

- [x] Support standalone `virtio-gpu-pci` as a fixed-mode primary without VGA.

---

## Phase 2 - Userspace

### Ring 3 and processes

- [x] Add i386 ring-3 code/data segments and a BSP TSS with a kernel stack.
- [ ] Add one TSS per CPU before allowing APs to execute user processes.
- [x] `run <ELF32 file>` allocates a separate page directory with supervisor
      kernel mappings, 4 KiB user pages and a user stack; it validates the ELF,
      enters ring 3 and frees the address space on return. GUI programs
      live in `apps/` and share the same process loader.
- [x] Preempt i386 user execution with the PIT and resume its saved register
      frame in a later slice. Processes have separate address
      spaces and kernel stacks on the BSP; `&` starts background jobs.
      `jobs`, `fg`, `bg` and `kill` work in both environments. QEMU
      covers child processes with 8 MiB and preemption alongside kernel AP
      startup with two CPUs and 64 MiB.
- [x] Park a process in BLOCKED state on empty keyboard input and wake it
      from the TTY when a key arrives. The kernel never waits inside the
      syscall or burns a time slice polling for the next character.
- [x] Replace the single stdin owner with a TTY line discipline and
      process-group/foreground-job policy, including backspace and raw mode.
- [x] Move scheduling and idle handling out of the TTY/desktop event loops
      into `kernel/sched/loop.c`, so both interfaces can be replaced without
      replacing the scheduler.
- [ ] Add kernel-owned run/wait queues and schedule user jobs on APs after
      per-CPU privilege-transition stacks and locking are in place.
- [x] Add parent-child relationships and `getpid`, `spawn`, `wait` syscalls.
      Parents wait without blocking the kernel, child statuses are retained
      until wait, and exiting parents orphan their children to the kernel.
- [x] Add session-local job groups, cancellation, stop and resume.
- [x] Deliver user handlers for INT, ABRT, TERM, USR1 and USR2 in ring 3.
- [x] Add per-thread masks, pending sets, sigaction, restartable I/O and WINCH.
- [x] Nest signal frames per thread and report sender metadata with SA_SIGINFO.
- [ ] Distinguish signal deaths from ordinary exit codes in child waits.
- [x] Route process standard streams through terminal/TTY file descriptors
      so `run` works from the graphical terminal too.
- [x] Processes have separate address spaces, kernel stacks, PIDs, exit
      status and 16-slot descriptor tables. Open objects retain RAM files
      across rename, unlink and path reuse without snapshot copies.
- [x] Inherit a working directory for relative paths.
- [x] Preemptible joinable user threads, independent FPU state and errno,
      private mutexes, conditions, semaphores, word waits and `poll`.
- [ ] Add detached workers, thread attributes, cancellation
      and per-thread audio and network waits.
- [x] `exec` loads an ELF into a fresh address space with a user stack,
      `argc`/`argv` and an entry point; the booting shell owns the initial
      arguments.
- [x] Inherit the parent's environment independently of session credentials.
- [ ] Support relocatable executables. Basic dynamic
      linking works for self-contained `.so` files, but not arbitrary
      Unix/Linux libraries.
- [x] Use `spawn` plus `exit` and `wait` as the initial process lifecycle,
      rather than requiring `fork`/copy-on-write. `spawn` accepts ELF32
      files from ramfs and mounted volumes.
- [x] Validate mapped user pages in console `read`/`write` and reject bad
      pointers without a kernel fault.
- [x] Copy validated user pathnames into the kernel; transfer file reads
      through a kernel bounce buffer rather than handing device code a
      virtual user pointer.
- [ ] General copy-in/copy-out helpers with fault recovery for future VFS,
      IPC and ioctl syscalls.
- [x] A fault in ring 3 terminates the process instead of calling `panic()`.
- [x] Raise #NM instead of exposing the kernel's FPU/SSE registers to ring 3;
      restore the kernel's FPU availability after process exit.
- [x] Add per-process FPU/SSE state so userspace can use floating point
      without sharing the kernel's state.
- [ ] Prevent a process's user mapping at 1 GiB from masking physical
      identity-mapped kernel RAM on machines with more than 1 GiB, by
      separating kernel virtual mappings from physical addresses.
- [x] Reject overlapping/W+X segments and protect executable pages
      read-only after loading. A userspace write to text now faults.
- [ ] Add an NX-capable backend where supported; page tables without PAE
      cannot mark writable stack/data pages non-executable.
- [ ] Reserve a low-memory base userspace program separately from the
      application archive. On 4 MiB the loader intentionally omits the entire initrd.
- [x] Preserve foreground job control with catchable Ctrl+C.

### Syscall interface

- [x] `int 0x80` ring-3 syscall gate with `exit`, process-blocking keyboard `read`,
      console `write`, read-only `open`/`read`/`close` for memory-backed VFS
      files, `getpid`, `spawn` and `wait`.
- [ ] Add a fast syscall entry if useful after the ABI stabilizes.
- [x] Place the current syscall numbers under `sdk/include/uapi/ciel/`;
      the sample userspace binaries include only this public header.
- [x] Build `system/coreutils/cat.c` against `libciel`, `libc` and the SDK
      without kernel-private headers.
- [ ] Extend the public errors in `sdk/include/uapi/ciel/errors.h` to
      remaining process and device calls that return a generic `-1`.
- [x] Expose only integer descriptors, PID values and validated user buffers
      in the active syscall ABI.
- [x] Remove app callbacks from the active desktop registry: an executable
      pathname is the only menu launch target. Keep kernel-internal callbacks
      limited to trusted UI code until the compositor moves to userspace.
- [x] Native system calls, with standard source interfaces in libc.
- [x] Use standard file I/O, pipes and redirection in the base utilities
      and shell. Retain native job control, staging and desktop operations.
- [ ] Extend `posix_spawn`, `waitpid`, `exec` and device control for ports.

### VFS

- [x] Shared open-file descriptions, 64-bit offsets, lazy disk directories,
      reference-checked unmount, cancellable ranges and shared sector cache.
- [x] Write back disk pages by age, pressure and eviction for all VFS clients.
- [x] Writable FAT16/32 and EXT2 with an explicitly selected EXT2 profile.
- [x] Create managed MBR/GPT volumes, with mirrored GPT tables and CRC validation.
- [x] Read and write a journal-free EXT4 profile with inline extents.
- [x] Format and recover a bounded JBD2 profile; promote and collapse an extent leaf.
- [x] Recover explicitly selected journaled account volumes at boot.
- [ ] Support general JBD2 recovery, deeper writable trees and checksummed EXT4 writes.
- [x] Mount, write and format single-FAT exFAT with 512-byte sectors.
- [x] Mount clean NTFS 3.x volumes read-only and read ordinary data streams.
- [x] Format and write bounded NTFS data volumes with Ciel redo recovery.
- [x] Support exFAT and managed NTFS installations with multi-leaf NTFS subdirectories.
- [ ] Handle Windows NTFS logs, general allocation runs and deeper index trees.
- [x] Read plain ISO 9660 and Joliet data discs on IDE and AHCI.
- [x] Read physical-partition UDF DVDs without an ISO 9660 bridge.
- [ ] Read UDF virtual, sparable and metadata partition maps.
- [ ] Support deferred unlink on disk, concurrent VFS execution beyond the
      BSP, and recovery beyond offline filesystem checks.
- [ ] Expose typed device enumeration and inspection to applications.
- [x] Project the signed-in home and enforce group policy on global state.
- [ ] Per-inode ownership, supplementary groups and finer access checks.
- [ ] Remove `FS_NAME_MAX` = 64 from the in-memory node (fixed-size name per node).
- [x] Select a read-only ISO or EXT2 system root without importing an initrd.
- [x] Notify subscribers of directory changes, including overflow/rescan.
- [x] Refresh the active Files directory and warn about external document
      changes in Text Editor, with a separate-copy recovery action.
- [x] Detect direct USB storage insertion and offer read-only mount, ask or ignore.
- [x] Resolve symbolic links with bounded traversal and namespace checks
      on RAMFS and EXT2. Show the current user's desktop directory and
      seed removable app links once per profile.

### IPC

- [x] Anonymous pipes and PTYs with descriptor duplication.
- [x] Shared memory regions, read-only delegation and unmap on exit.
- [x] Bounded local message channels with descriptor passing.
- [x] Wait for descriptors, windows, timers and child exit in one call.
- [ ] Add service discovery with protected system names and owner lifetime.
- [ ] Allow explicit child descriptor slots beyond the three standard streams.
- [x] Report private, shared, graphics and compositor cache costs by PID.
- [ ] Measure small allocations before adding reclaimable object caches.
- [ ] Account for queued IPC and enforce per-app budgets under pressure.

### TTY and console

- [x] `kernel/tty/`: TTY core with a line discipline (canonical and raw
      modes, echo, control characters).
- [x] Use one console interface for VGA text and firmware framebuffer text.
- [ ] Move non-console graphics out of the kernel with the compositor.
- [ ] Virtual terminals and switching; the display is handed to and reclaimed
      from a graphical process.
- [x] Pseudo-terminals for the graphical terminal emulator.
- [x] Anonymous `openpty`, window geometry and independent canonical, echo
      and signal control via `termios`.
- [x] Add per-reader VMIN/VTIME deadlines, output drain and queue flushing.
- [x] Share VT cursor, erase, visibility and SGR decoding across console and Terminal.
- [x] Add scrolling regions, alternate screen and a Ciel terminfo description.
- [ ] Extend output processing and programmable control keys for ncurses.
- [ ] `klog` to a ring buffer readable from userspace.
- [ ] Panic screen: stop depending on `gfx_*` drawing primitives
      (`kernel/core/panic.c`); render through the console.

### libc and SDK

- [x] Separate the C runtime, syscall wrappers, graphics, widgets and
      startup code. Applications build without kernel sources or private headers.
- [x] Native heap, anonymous mappings, errno, initial stdio, time, libm
      and descriptor APIs. Run upstream zlib with the SDK on a Pentium.
- [x] Run the stock Lua 5.4.8 interpreter and compiler with C locale,
      floating-point parsing, UTC calendar, temporary files and setjmp.
- [x] Buffer and lock streams; scan integer, character and string fields.
- [ ] Extend formatted input to streams, floats and scansets.
- [x] Add positioned I/O, truncation, file identity and advisory record locks.
- [x] Install an SDK sysroot (`build/sysroot/usr/include`, `usr/lib`).
- [ ] OS-specific toolchain target (`*-ciel`) so `configure` scripts work.
- [x] Support the initial ELF32 dynamic linking subset and loader probes.

### Base system

- [ ] Supervise services and sessions from `system/init/`, with bounded
      restart attempts and a low-memory profile.
- [x] Run `system/shell/` in ring 3 with child processes and real pipes.
- [x] Split local tools into CoreBox and network commands into netutils.
- [x] Stream staged HTTP files with publication barriers and versioned User-Agent headers.
- [x] Add a process-owned TCP stream, libcrypto, libtls and verified HTTPS downloads.
- [x] Supply VirtIO entropy to TLS on pre-RDRAND CPUs.
- [x] Share RDSEED, RDRAND and VirtIO seeds between libcrypto and TLS.
- [x] Add TLS 1.3, shared crypto/TLS, x86 crypto dispatch, KDFs and AEAD.
- [x] Back getrandom and /dev/urandom with a kernel DRBG; add TPM 2.0 FIFO seeding and sealing.
- [x] Support direct TPM CRB with a shared PC Client MMIO buffer.
- [x] Expose Argon2id, pure Ed25519, X25519, SHA-3 and BLAKE2b in libcrypto.
- [x] Protect PCR-bound keys with salted sessions and encrypted TPM parameters.
- [ ] Validate PCR changes on physical TPMs and authenticate the storage parent.
- [ ] Add IP SAN support.
- [x] Use paged RAM files and offer a UUID-bound disposable EXT2 home for QEMU.
- [x] Commands that reach into kernel internals (`crash`, network
      configuration, desktop control) become syscalls, device ioctls, or
      desktop IPC requests.
- [x] `ciel.mode=text` boots an interactive VGA shell, and its `desktop`
      command starts the existing graphical session (still ring 0).
- [ ] `kmain()` ends by starting `init`, rather than entering the desktop's
      kernel loop directly.
- [ ] Complete kernel command line parsing for `ciel.mode=text|desktop`,
      `init=`, `root=`; current text mode checks for a substring.

---

## Phase 3 - Desktop as an optional process

Depends on Phase 2 (processes, IPC, shared memory, VT handoff).

### Decouple the kernel from the desktop

- [ ] Remove the desktop entry points from `kernel/main.c` once the
      desktop runs as a process.
- [x] Discover global and personal bundles in `kernel/fs/catalog.c`.
- [x] Remove media decoder initialization, sources and SSE overrides from
      the kernel build.
- [ ] `desktop_shutdown()` becomes a `reboot`/`poweroff` syscall.
- [ ] Allow the kernel to link with `desktop/`, `apps/` and `libraries/`
      absent by replacing desktop dependencies with device interfaces.
- [ ] `resources/icons/atlas.bin` is linked into the kernel; ship
      icons as files in the image instead.

### Kernel interfaces the desktop needs

- [ ] Framebuffer device: mode query/set and `mmap`.
- [ ] Input event devices for keyboard and mouse. Today drivers push into
      ring buffers that the desktop loop drains directly.
- [ ] Keyboard layout handling moves out of the PS/2 driver into userspace
      (driver emits key codes).
- [ ] Expose the existing PCM syscall handle through an audio device node
      with a write interface; the mixer moves to
      userspace.
- [x] Expose IPv4 sockets and DNS A resolution through libc and native descriptors.
- [x] Multiplex outbound TCP channels, cache DNS records and expose streaming libhttp.
- [x] Reuse HTTP/1.1 connections for validated byte-range batches; add curl -r.
- [x] Stream native DEFLATE, zlib and gzip; batch same-origin GETs and resume interrupted transfers.
- [x] Share libdeflate between HTTP and images; stream ZIP, ustar and TAR.GZ through the native SDK.
- [ ] Add bounded ZIP and TAR writers and a transactional extraction policy for application bundles.
- [ ] Add cross-call connection pooling, on-disk resume across restarts and HTTP/2.
- [x] Exercise loopback and Ethernet UDP and TCP clients and servers in QEMU.
- [x] Support nonblocking connects, SO_ERROR and TCP half-close.
- [x] Respect TCP receive windows, probe zero windows and support socket
      timeouts and listener address reuse.
- [x] Add numeric IPv6, TCP/UDP loopback and local-link neighbor discovery.
- [x] Slide TCP socket windows and back off on loss; test dropped segments.
- [x] Resolve AAAA, discover a router, probe a SLAAC address and route off-link.
- [x] Add TCP fast retransmit, partial ACK recovery and bounded TIME_WAIT.
- [x] Verify HTTPS over IPv6 on TLS 1.2 and 1.3.
- [x] Reassemble TCP gaps, report SACK blocks and estimate RTT for data retries.
- [x] Support HTTP over IPv6 and query router-advertised IPv6 DNS servers.
- [x] Track all SACKed bytes per write, repair multiple holes and negotiate window scaling.
- [ ] Add RFC 6675 pipe estimation, persistent settings, multiple
      interfaces and multiple SLAAC prefixes.

### Compositor and client protocol

- [x] Share a paged file picker for open, multi-select, folders and save targets in libui.
- [x] Move selection into an IPC-backed system window for Music Player, Text Editor
      and Image Viewer; keep editor conflict checks in the caller.
- [x] Start Text Editor unnamed, browse on first save, and add menus, line numbers and search.
- [x] Reuse a UTF-8 gap buffer, sparse line index and history in Text Editor.
- [x] Add literal replacements, CRLF navigation and line jumps.
- [x] Share split panes, grid hit testing and themed row selections in libui.
- [x] Wrap UTF-8 documents on visual rows without changing stored line breaks.
- [x] Recover editor drafts separately from the source file after a process exit.
- [x] Highlight C headers and sources with theme colors and cached lexical spans.
- [x] Add editor tabs with independent histories, watches and recovery slots.
- [x] Share a bounded thumbnail cache across applications with revision and user isolation.
- [ ] Expose notifications and support multiple windows per process.
      Resolve handles by PID and window, route events, waits, surfaces
      and timers per handle, and let dialogs close independently while
      preserving existing one-window clients.
- [ ] Share typed clipboard offers and drag-and-drop across applications.
- [x] Save themes, wallpaper, screen mode, audio and input preferences in
      each user's home, including Live RAMFS across sign-outs.
- [ ] Add proportional fonts and scaling.
- [ ] `desktop/` builds to a standalone system binary.
- [ ] Define the client protocol: connect, create/destroy window, attach
      shared-memory buffer, damage, title, input and focus events, close
      request.
- [ ] `window_t` currently holds an `app_class_t` vtable the desktop calls
      into (`draw`, key, mouse, tick). Replace with protocol messages; the
      desktop never executes client code.
- [ ] Each client renders into its own shared buffer; the compositor only
      composites. A hung client no longer freezes the desktop.
- [x] Provide tile drawing in `libraries/libgfx/` and reusable widgets and
      text cells in `libraries/libui/`.
- [ ] Adapt `libui` to the future compositor protocol.
- [x] Launch programs by executable path through `process_spawn`.
- [ ] Add safe, versioned userspace manifest metadata and GUI application
      communication once the compositor client protocol exists.
- [ ] Notifications, wallpaper and other `desktop_*` calls become protocol
      requests.
- [ ] Starting the desktop from a TTY and exiting back to it; restart after a
      crash without rebooting.

### Applications

- [x] Package each program in `apps/` as a `.app` directory with a manifest.
- [x] Run `system/shell` as a child of Terminal through a pseudo-terminal.
- [x] Link Image Viewer and Media Player with the shared ring-3 BMP and
      WAV libraries.
- [ ] Extend manifests with file associations.
- [ ] Port the remaining host-only media decoders to ring 3.

---

## Phase 4 - Porting and ecosystem

- [ ] `toolchain/`: reproducible cross-toolchain build with pinned binutils
      and GCC versions and Ciel target patches.
- [ ] `ports/`: recipe format (source URL, checksum, patches, build steps)
      and a driver script.
- [x] Recompile zlib and Lua from unmodified source outside the base image.
- [x] Test stock ncurses on console and PTY, and SQLite contention and
      hot-journal recovery on a synchronized disposable EXT2 volume.
- [x] Exercise an external terminal editor and cuts before and after journal commit.
- [x] Add restartable wide-character conversions and common terminal widths.
- [x] Generate optional Unicode category, width and simple case tables.
- [x] Validate optional NFC/NFD and extended graphemes against the UCD.
- [x] Test SQLite WAL isolation and checkpointing between processes.
- [x] Interrupt SQLite WAL transactions and checkpoints on EXT2 and EXT4.
- [x] Run upstream TinyXML-2 xmltest from a temporary C++ image.
- [x] Exercise the stock Duktape engine in an isolated JavaScript probe.
- [x] Exercise QuickJS in a private image with Ciel UTC local time.
- [x] [Package format and personal installation](docs/packages.md) for third-party apps.
- [ ] Users, groups and permission checks.
- [ ] Move DNS and DHCP transactions to a userspace service.
- [x] Preserve UTF-8 tags and navigate by cluster in the editor, libui inputs and Terminal output.
- [x] Decode UTF-8 in Terminal and the boot console, including split writes.
- [x] Support optional Unicode PSF2 8x16 fonts with bitmap fallback on canvases.
- [x] Rasterize optional TrueType outlines on demand with a bounded glyph cache.
- [ ] Add TrueType, shaping, wider terminal cells and non-ASCII keyboard layouts.
- [ ] Second architecture to validate the `arch/` split.

---

## Cross-cutting

### Testing

- [x] Move `kernel/core/selftest.c` to `tests/kernel/`.
- [x] Keep VM helpers and active scenarios under `tests/qemu/` and
      programs that run inside Ciel under `tests/userspace/`.
- [x] Link `tests/kernel/selftest.c` only into `build/ciel-test.elf`.
- [ ] Expand host coverage to FAT and `kernel/net` packet parsing.
- [ ] Fuzz the parsers that take untrusted bytes: ELF, tar, FAT, MBR, DHCP,
      DNS, TCP.
- [ ] Syscall-level test suite run inside QEMU once userspace exists.
- [ ] Text-mode boot test in CI (no desktop) once Phase 2 lands.

### Kernel hygiene

- [x] Group shared kernel headers by subsystem and keep the SDK UAPI separate.
- [x] Dispatch syscalls through `handlers.def` and share checked user copies.
- [x] Separate process lifetime, execution, waits, paging, image loading,
      activation, descriptors, sessions, paths and dynamic library handles.
- [x] Split desktop widgets, input, window drawing and surface caching.
- [x] Separate VFS node lifetime, namespace, lookup, write policy and mutations.
- [x] Split ELF metadata, symbols, versioning, relocations and callbacks.
- [ ] Kernel configuration mechanism to enable or disable drivers and
      subsystems at build time.
- [ ] Stack traces with symbol names in the panic output.
- [x] Keep decorative boot waits in verbose mode only, with separate BIOS timeout.
- [x] Keep Explorer cursors across pages and make oversized documents read-only.
- [x] Publish syscall error constants and propagate VFS failures in file operations.
- [ ] Extend detailed errors to remaining device and process operations without
      changing the existing job-control or application result conventions.
- [ ] Hard-coded `SCREEN_WIDTH`/`SCREEN_HEIGHT` 1024x768 in `kernel/main.c`.
- [ ] Coding style document and a `clang-format` configuration.

### Decisions taken

| Decision | Outcome |
|----------|---------|
| PC target | i386 is kept; x86_64 deferred |
| Process creation | `spawn` with explicit descriptor mappings |
| UI on small screens | Single desktop that always adapts to the mode the display driver reports |
| Desktop packaging | Optional separate process in `desktop/`; text mode is the base system |

### Open decisions

| Decision | Blocks |
|----------|--------|
| BIOS only vs UEFI | Console backend, framebuffer discovery |
| Persistent filesystem format | VFS write path |
| Signals vs event-based notification | TTY job control, libc |
