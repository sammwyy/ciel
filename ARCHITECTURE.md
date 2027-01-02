# Ciel Architecture

This document describes two things:

1. **Current architecture** - what the code in this repository does today.
2. **Target architecture** - where the system is heading, and which directory
   each piece belongs in.

The work needed to get from (1) to (2) is tracked in [TODO.md](TODO.md).
Anything under "Target" is a design proposal, not a description of existing
code.

---

## 1. Current architecture

### 1.1 Summary

The desktop compositor and window manager run as a standalone ring-3 server
(`/system/bin/desktop.elf`) managed by the service supervisor. The console and
Terminal each launch `/system/bin/shell.elf` in ring 3. Other programs run
through a command, an explicit ELF path or the desktop menu.
The scheduler runs ring-3 processes from a growable table across the boot
processor and online application processors (APs). Timer preemption keeps the
system responsive when a user program loops. Processes have console I/O and
filesystem access through private integer descriptors (scaling dynamically from
32 to 64 with RAM) over RAM and mounted filesystems.
User programs can create child processes with `spawn` and wait for their
exit without blocking the boot processor.

| Property            | Today                                                        |
|---------------------|--------------------------------------------------------------|
| CPU target          | i386 ABI (`-m32 -march=i586`), protected mode                |
| Boot                | BIOS VGA/VBE or x64 UEFI GOP, shared i386 handoff |
| Privilege           | Kernel ring 0; desktop server, shell, utilities and apps ring 3 |
| Paging              | Supervisor identity map (PSE); 4 KiB user pages per process  |
| Memory isolation    | Ring-3 programs cannot access the kernel or each other       |
| Processes           | On-demand slots, distinct address spaces and kernel stacks; parallel SMP ring-3 scheduling with soft affinity and work stealing |
| Threads             | 32 kernel slots; up to 8 preemptible user contexts per process |
| SMP                 | APs brought up via ACPI MADT + LAPIC INIT/SIPI; per-CPU GDT/TSS/FPU and one-shot LAPIC timers |
| Interrupts          | 8259 PIC, PIT or calibrated BSP LAPIC timer, per-AP one-shot LAPIC timers and wake IPIs |
| Syscalls            | `int 0x80`: VFS I/O, process lifecycle and listing, display device and named IPC services, GPU 3D submit, telemetry ioctls, keyboard ioctl, PCM audio |
| Filesystem          | RAM namespace, ISO9660 or EXT2 system, optional EXT2 profile, FAT16/32, exFAT, restricted EXT4 and NTFS, read-only UDF |
| Network             | Ethernet/ARP/IPv4/ICMP/UDP/TCP/DHCP/DNS in the kernel, TLS 1.3/1.2 in user space (1.2 only on minimal) |
| Graphics            | VirtIO VGA/GPU, DISPI, SVGA II, VBVA or firmware; optional 2D blits, hardware cursors and VirGL 3D / SVGA3D hardware acceleration |

### 1.2 Boot flow

```
Ciel x64 UEFI loader (boot/uefi, GOP, ACPI and EFI memory map) or
Ciel BIOS loader (boot/bios/loader.asm, El Torito or boot/bios/mbr.asm)
  -> E820, RSDP, BIOS drive, root selector, driver digest, display modes, PnP nodes and optional APM -> boot_info_t v7
  -> load kernel at 1 MiB, enter 32-bit protected mode
  -> kernel/arch/x86/boot.S     _start, 64 KiB boot stack
  -> kernel/main.c kmain()
       INIT_EARLY: diagnostic output and text console on VGA or firmware framebuffer
       arch_early_init(): GDT, IDT, PIC, FPU/SSE, identity paging, PIT, RTC
       PMM (low memory + kernel), heap
       async pool, event bus, threads, timers, driver model
       SMP bring-up
       INIT_INPUT, INIT_LEGACY: PS/2 input; create RAM root
       INIT_DRIVERS, INIT_BUS: register built-ins, enumerate PCI, publish ISA/APM, bind devices
       INIT_HOST, INIT_COMPANION: legacy ATA fallback, EHCI/xHCI before OHCI/UHCI
       storage_discover(): probe all published disks and mount read-only volumes
       storage_root(): project system trees, seal, load matching verified modules
       INIT_FALLBACK: built-in fallback drivers; network + DHCP
       select memory profile and report disabled features
       if graphical: try firmware framebuffer or ranked DISPI modes
       start_session(): activate profile, authenticate via graphics or TTY, refresh catalog
       if text: tty_start(); kernel_loop_run(tty_step); desktop command resumes kmain
       graphical session: desktop_start(); kernel_loop_run(desktop_step)
```

`tty_start` launches the protected shell on the text console. `desktop`
syncs storage, exits that session and resumes graphics startup; there is no
switch back once graphics starts. If no shell is available, the kernel has
only a recovery monitor (`mem`, `retry`, `reboot`, `shutdown`). Power actions
require the controlling system shell started directly or by the official
Terminal, not a command name. The fault hook is linked only in the test image.

```
VGA + keyboard -> console TTY -> shell.elf
Terminal.app   -> PTY master <-> slave -> shell.elf
shell.elf      -> built-ins or spawn_io -> CoreBox, netutils, bundle or standalone ELF
```

Each user process has a private address space, a 16 KiB kernel stack and
an initially 8 KiB user stack that grows by fault up to 64 KiB. The BSP
validates user buffers at syscall entry. Each of 16 slots references a
shared open description, including standard input, output and error.
A spawn copies only the three requested references and the command
environment. A pipe has one 4 KiB ring; a PTY has two. On a full write
or empty read the kernel saves the interrupt frame and parks the caller.
Data, space or last close wakes waiters to retry in their own address
space. The GUI master instead returns immediately; events wake its owner.

`ciel_wait_many` snapshots a bounded wait set only when a call blocks.
Channel, window and child notifications mark it for rechecking. Before
dispatch, the BSP samples readiness again or completes the timeout. Only
the target address space receives the results. Terminal uses this path
for PTY output, queued input, window events and shell exit.

Message endpoints transfer a single open description per packet. The
queue holds a reference until receive or disconnect. Endpoints themselves
cannot be attached, preventing cycles. Shared regions own zeroed physical
frames; descriptors, read-only views and mappings retain the region
independently. See [descriptors and sessions](docs/programs.md#descriptors-and-sessions).

The shell edits the prompt in raw mode. Releasing a held foreground group
switches the terminal to cooked input. Ctrl+C cancels that group; Ctrl+Z
stops it and interrupts the owner's wait. Background jobs may write but
must regain the foreground to read the terminal. Exits release mappings
and descriptors before reporting status. A parent collects only its own
children. Uncollected root statuses may be reused under slot pressure.
PTY hangup or session-owner exit schedules termination even for blocked
and stopped members. Applications opened through the document resolver
retain parentage for wait but are not terminal jobs.

The boot CPU checks CPUID, x87 and PSE before paging. Without a local
APIC the scheduler uses CPU 0 and the PIC; it does not access LAPIC MMIO.
AVX2 CPUs with a compatible XSAVE layout use 832-byte, 64-byte aligned
images with XCR0 limited to x87, SSE and YMM. Otherwise CPUs with both
FXSR and SSE use FXSAVE/FXRSTOR (512 bytes). Older CPUs use
the 108-byte FNSAVE/FRSTOR format with a full x87 tag word. All scheduled
cores must agree on the context format. SSE2 is not a prerequisite.
The first user FP instruction traps to allocate the process image. Later
dispatches restore that image before returning to user mode, even if the
interrupted instruction was in the middle of a SIMD compression round.
Kernel C uses general registers only. Wide XRGB rows can use two x86
assembly routines when SSE2 and OSFXSR are available and CR0.TS is clear.
They save and restore the only vector register they touch (XMM0 or YMM0). The
original kernel state is restored on every return to the BSP loop, including
faults and waits. CPUID leaf 7 EBX bit 9 selects enhanced REP strings
for bulk copies and byte fills; neither path changes the i586 build baseline.

### 1.3 Kernel subsystems

| Area        | Location                              | Notes |
|-------------|---------------------------------------|-------|
| Arch        | `kernel/arch/x86/`                    | boot stub, GDT, IDT, ISR stubs, PIC, PIT, RTC, CPUID, paging, PMM, ACPI, LAPIC, SMP trampoline, context switch |
| Core        | `kernel/core/`                        | spinlocks, async state machines, timers, event bus, driver model, logging, panic |
| Scheduling  | `kernel/sched/`                       | kernel loop, threads, mutexes/events |
| Loader      | `kernel/proc/`                        | ELF32 loader and dynamic linker, asynchronous process lifecycle |
| Syscalls    | `kernel/syscall/`, `sdk/include/uapi/ciel/` | `int 0x80` ABI, user pointer validation |
| TTY         | `kernel/tty/`                         | console, bounded pipes, PTYs and line discipline |
| Memory      | `kernel/mm/`                          | first-fit coalescing heap, DMA buffers |
| Drivers     | `kernel/drivers/<class>/`             | PCI, ISA, display, input, storage, USB, Ethernet, Wi-Fi, PCM and power; see the [hardware matrix](docs/hardware-catalog.md) |
| Filesystem  | `kernel/fs/`                          | namespace, open files, RAMFS, FAT, EXT2, ustar, ranged I/O, block cache and partition readers |
| Network     | `kernel/net/`                         | Ethernet through TCP, DHCP, DNS, async jobs |
| Graphics    | `kernel/gfx/`                         | back buffer, dirty-region present, primitives, clipping, 8x16 font |
| Shell       | `system/shell/`                       | line editor, parser, jobs, built-ins and regex used by grep |
| Lib         | `kernel/lib/`                         | freestanding `string` and `printf` |

**Internal boundaries.** Shared kernel contracts live in
`kernel/include/ciel/<subsystem>/`. The architecture supplies `<arch/...>`
from `kernel/arch/$(ARCH)/include/`. Local headers such as `proc/internal.h`
and `drivers/usb/host.h` are private to their implementations. No kernel
include path is needed to build applications.

- `kernel/syscall/handlers.def` maps SDK numbers to handlers. `dispatch.c`
  checks the caller and rejects holes and out-of-range numbers. Handlers
  receive the register frame so they can suspend or return a 64-bit offset.
  `usercopy.c` checks addresses before copying; direct transfers still
  validate the entire borrowed range with `process_user_buffer`.
- `kernel/proc/process.c` owns the process table and cleanup. `activation.c`
  selects an existing instance or starts an image through `spawn.c`.
  Descriptors, sessions, paths, library handles and text faults have separate
  implementations. `execution.c` restores the address space before `wait.c`
  delivers deferred results.
- `desktop/shell/desktop.c` coordinates polling, IPC tile uploads and damage
  inside the standalone ring-3 `/system/bin/desktop.elf` server supervised by
  the service manager. Menu, tray, icon, workspace, calendar, tooltip and
  notification state stays with the desktop process. The window manager
  separates stacking and lifetime from input, geometry, decoration drawing,
  multi-rect opaque occlusion culling and optional band composition (automatic
  at 16 MiB RAM or less). Clients connect over named IPC services with
  dynamically negotiated shared-memory tile rings (`64/32/16 KiB`) and a
  RAM-scaled client ceiling (`24/40/56` concurrent GUI apps).

**Adding a built-in driver.** Add the source to the target's `drivers.mk`.
Use `REGISTER_DRIVER(descriptor)` for a normal PCI driver, or
`REGISTER_DRIVER_AT(phase, descriptor)` if probing must wait for another
phase. `INITCALL(phase, function)` covers setup without a matching bus
device. The linker retains `.ciel.init.*` records even with `--gc-sections`.
Use phases, not link order, for dependencies. Early callbacks cannot use
the heap. The first binding pass follows bus enumeration; later registrations
probe only the new driver against unbound devices. Verified `.ko` modules
still use `driver_register` and `driver_unregister` at runtime.

### 1.4 Scheduling

Kernel threads have private stacks and are preemptible by the BSP timer. On the
boot processor, `kernel/sched/loop.c` owns the idle loop and pumps bounded
audio, bus, async, thread, process, filesystem and timer work before calling
an optional UI tick. `tty_step()` and `desktop_step()` handle only their
respective input and display state; the same loop advances workers when no
UI callback is installed. The boot flow changes from text to graphics by
returning from the text loop and starting the desktop loop.

- The calibrated ARAT LAPIC or fallback PIT runs at 1 kHz when active.
  At idle the BSP programs one interval up to 50 ms (4 ms with polled USB HID),
  shortened for thread, wait set, kernel timer and desktop deadlines.
  An IRQ can wake the BSP sooner: latch the remaining count before
  restoring periodic preemption. Active playback, queued reads, runnable
  work and captured pointer motion retain the short tick. Idle time is
  elapsed guest milliseconds, not the number of timer interrupts.
- The loop calls `process_schedule()` on the BSP for a READY ring-3 job for
  at most 5 ms, while online APs independently dispatch READY ring-3 jobs via
  `process_schedule_ap()`. Ring-3 user code executes in parallel across all
  online cores without locking; syscalls, page faults and kernel-loop steps
  serialize shared kernel state (VFS, drivers, IPC and process tables) behind
  a fast-path global kernel lock (`kernel/core/kernel_lock.c`) that becomes a
  no-op on single-core machines.
- Each online AP owns a dynamically allocated GDT/TSS (`esp0` kernel stack and
  user TLS `FS`/`GS` descriptors), per-CPU kernel return ESP, per-CPU
  FPU/SSE/AVX2 save area, and a one-shot LAPIC preemption timer armed only
  while running a ring-3 process (zero extra interrupts while idle in `HLT`).
- Scheduling uses soft affinity (`last_cpu`) to preserve L1/L2 cache and TLB
  locality, with work stealing when a core's local matches are exhausted.
  Process spawns, IPC/wait wakeups, signals and remote kills send targeted
  LAPIC wake IPIs to idle or running APs.
- Application processors run `thread_run(4)` for kernel workers, then
  `process_schedule_ap()` for ring-3 processes, and sleep with `sti; hlt`
  when neither has work. `parallel_for` lends idle AP stacks to a synchronous
  batch of disjoint tile rows or wallpaper stripes.
- Timer preemption can transfer control to another worker before `thread_run()`
  resumes; its pending state is committed for the worker that actually
  returned to the scheduler.
- `thread_spawn_pinned()` restricts a kernel worker to the boot processor for
  subsystems that require BSP ownership.

Per-CPU run queues and fine-grained locks for hot syscall paths (private page
faults, IPC and futex waits) remain future work.

### 1.5 Desktop, libraries and applications

- `desktop/` builds `/system/bin/desktop.elf`, the standalone ring-3
  compositor, window manager, taskbar, start menu and workspace shell,
  communicating with the kernel through `/dev/display` and with apps over
  named IPC channels and shared-memory tile rings.
- `libraries/` provides shared userland libraries (`libui`, `libgfx`,
  `libfont`, `libgl`, `libgameng`, `libpkg`, `libarcade`, `libfsfmt`,
  `libimage`, `libaudio`, `libcrypto`, `libtls`) alongside static format
  archives. `libgl.so.1` routes 3D rendering through `CIEL_IOCTL_GPU3D_SUBMIT`
  (`VirGL 3D` or `SVGA3D`) when hardware acceleration is available, falling
  back transparently to software CPU rasterization.
- `apps/`, `system/coreutils/`, `sdk/examples/` and `tests/userspace/` supply
  separate ELF32 programs. The linker uses the SDK startup object for
  programs that define `main`. Low-level examples and probes can supply
  their own `_start`.
- `libimage` and `libaudio` discover [ring-3 providers](docs/programs.md#provider-declarations).
  BMP and WAV expose direct functions and provider tables in the same file.
  The other providers wrap stb_image, simplewebp, stb_vorbis, minimp3 and dr_flac with bounded
  user memory. The old kernel-facing adapter code remains host-test only.
- `kernel/proc/elf/dynamic.c` follows bounded ELF32 `DT_NEEDED` chains
  and manages handles. `metadata.c`, `symbols.c` and `versions.c` parse
  the dynamic section and resolve versioned symbols. `callbacks.c` tracks
  initializers and finalizers. `relocation.c` applies library relocations
  (`R_386_RELATIVE`, `R_386_32`, `R_386_GLOB_DAT` and `R_386_JUMP_SLOT`)
  only to private writable pages. SysV `DT_HASH` and bounded GNU `DT_GNU_HASH` tables
  support eager symbol lookup. Cyclic dependencies, invalid hash tables
  and invalid relocation targets fail
  loading. At most 32 resident ET_DYN objects occupy distinct page-aligned
  regions sized to their load segments. The first-fit allocator confines
  them to the space between the executable and the 64 KiB IPC window below TLS, rejecting
  overlaps or objects that cannot fit; there is no per-object 64 KiB cap.
  `kernel/arch/x86/paging.c` maps their cached read-only physical frames
  into each process and gives each process private writable pages.
  A cache slot identifies the resolved file, not its SONAME. Private
  `lib/` precedes `/system/lib` except for reserved system names. Personal
  catalog apps also search `~/.lib/` between these locations. Global and
  standalone executables never search personal libraries. The loader validates
  `DT_INIT`/`DT_INIT_ARRAY` and queues at most 32 user entry points per
  process. Libc startup and the `libciel` loader wrapper consume that queue in ring 3
  after relocation and dependency initialization. `dlclose` counts direct
  opens and retains the dependency closure of all active handles and
  executable `DT_NEEDED` roots. Once unreachable, a library's private pages
  are unmapped and freed. Unused immutable frames may be reused or
  evicted; editable files leave the cache before their bundle is unpinned.
  Crossing the idle frame budget evicts the least recently released
  libraries first. Under pressure the BSP drops idle libraries before
  reclaiming blocked processes' immutable ISO code, including SDK
  executables with dynamic imports. Link metadata is never demand-paged.
  `DT_FINI` and `DT_FINI_ARRAY` callbacks are validated and invoked by
  the runtime in ring 3, in reverse dependency order on clean exit or before
  `dlclose` unmaps a library. Both executable linker scripts keep sorted
  `.init_array` and `.fini_array` entries in the read-only segment. They are
  statically resolved, not dynamic tags for the kernel to interpret. The
  initial stack holds the shared exit-handler list; each thread control block
  points to it. Faults and kills skip destructors.
  ELF32 i386 TLS uses a private process page, a `%gs` segment with
  per-module bounds in its thread control block, and bounded `PT_TLS`
  templates. The loader handles `R_386_TLS_TPOFF`, `R_386_TLS_DTPMOD32`
  and `R_386_TLS_DTPOFF32`, including symbols imported from a dependency.
  The ring-3 `libcielrt.so` implements the i386 `___tls_get_addr` entry.
  `dlsym` returns process-local pointers for exported TLS. Bounded ELF
  `DT_VERSYM`/`DT_VERDEF`/`DT_VERNEED` records select matching symbol
  definitions for imports, including transitive libraries; `dlvsym`
  selects a specific export and `dlsym` skips nondefault versions.
  Worker threads have their own `%gs` control block and `errno`, but
  cannot yet use libraries with `PT_TLS` templates. Weak-version fallbacks
  and lazy binding remain unsupported.
- `kernel/proc/threads.c` allocates a group on demand. The scheduler picks
  a process first, then rotates runnable contexts within its slice budget.
  Registers, FPU images, deadlines and wait sets are thread-local; the
  address space, PID, descriptors and window handles are shared. Only one
  user context can enter the kernel at a time. Word waits compare and sleep
  in one dispatch, and blocked pipe, window and child calls retry the trap
  with fresh user-buffer validation. Returning from `main` ends the process.
- `kernel/proc/signals.c` allocates dispositions on first use. Delivery
  saves the interrupted frame and FPU image in the kernel, then dispatches
  through libc on a checked user stack. The return syscall takes no register
  values from userspace. Ctrl+C targets the foreground group; the shell's
  stop, resume and forced cleanup paths remain separate.
- IPv4 sockets share open descriptions, readiness and per-thread waits
  with other files. The pinned network worker owns Ethernet and stream
  progress; it keeps queued data in kernel memory across ARP waits, never
  retaining a user pointer. Last close detaches the file before the worker
  reclaims an endpoint. Loopback works without a driver or a DHCP lease.
- [Live boot](docs/live.md) does not import an archive. Only loader
  code, the kernel and AP trampoline enter RAM before storage discovery.
  The ustar reader remains independently testable, not part of Live startup.
- `kernel/fs/vfs.c` seals `/system`, `/apps`, `/volumes` and the test tree.
  Mutations check the resolved ancestry, including both ends of moves.
  The storage layer publishes a detached root only after probing succeeds. No
  recursive directory import is needed. See [storage](#storage-contract).
- `kernel/fs/catalog.c` indexes direct `.app` children of `/apps` and
  `~/.apps` in text and graphical sessions. Each record owns one tokenized
  manifest, its path and export records. Immutable targets need only metadata
  during discovery; editable targets also undergo the ELF header probe.
  `refresh` builds a replacement index before releasing the old one. The
  desktop rebuilds menus on catalog changes. Visible icons come only from
  `CIEL_PATH_DESKTOP`; a per-profile seed marker keeps deleted defaults
  from returning. Structural VFS changes refresh the displayed page, not
  every paint or file write. Launch checks
  the manifest revision and re-resolves the target, not a cached node pointer.
  See [the manifest and resolution rules](docs/programs.md#manifest).
- `kernel/fs/handlers.c` resolves session actions against that same catalog.
  It reads small preferences and the system media signatures, not decoder
  code or a second app registry. The chooser in libui pages through copied
  results; the kernel rechecks the selected ID at use. Explicit app icons
  target IDs; generic Files and Terminal actions target roles. Personal
  handlers are never used to resolve kernel services, drivers or libraries.
- `process_spawn()` receives a resolved file, a working directory and
  arguments. The bundle ancestor determines identity and library search;
  `argv[0]` cannot select either. A running process pins its bundle against
  mutation and carries its own ID and executable basename across refreshes.
  Non-root working directories are copied on demand. Explicit paths also
  run standalone ELF files from ramfs or a read-only volume. All entry
  points use the same ring-3 loader.
- Single-instance lookup scans live graphical entries in the current
  single-session process table by pinned bundle and app ID, before a window
  need exist. No persistent PID index survives death or slot reuse.
  `wm_focus` restores existing windows. One copied path per pending
  activation is allocated on demand and delivered ahead of the ordinary
  GUI ring so input overflow cannot evict it. Reactivation returns zero,
  never a waitable PID. See [activation](docs/programs.md#activation).
- The `legacy-native-apps` tag preserves the former fixed-slot apps and
  their function-pointer ABI. The current kernel reserves no app arena.
- The trusted compositor offers multiple process-local window handles, text-cell
  frame submission (bounded copy-in) and blocking keyboard/mouse/resize/close
  events. The process table wakes only the blocked owner of a window.
  It also accepts one bounded XRGB8888 surface per window, configured against
  the current client rectangle and updated with validated, copied 64x64
  tiles. The 4096x4096 geometry limit matches the display driver. Each
  generation has a separate 3 MiB ceiling on encoded pixel data, not a
  reservation. The damage bitmap costs 512 bytes per libui view.
  `desktop/window_manager/tiles.c` stores a uniform tile as one color.
  Other compressible tiles use runs of up to 256 identical RGB pixels,
  using the unused X byte for the run length. Dense
  tiles stay raw. Only changed tiles get staged replacements. Until commit,
  overlapping windows and resizes see the last published generation. The
  BSP runs user syscalls and desktop composition serially; no compositor
  pointer crosses the ABI. Cancel discards staged tiles. A large repaint of
  incompressible pixels can temporarily need two generations. Configuration
  allocates a slot table, not a reservation for future pixel uploads.
  The compositor
  supplies a size-negotiated semantic palette (old 40-byte callers only
  receive that many bytes). `libraries/libui/widgets.c` handles layout,
  controls, signals and paint callbacks. `libraries/libgfx/` draws into
  the current tile and fetches icons from `resources/icons/atlas.bin`
  through `CIEL_SYS_ICON`. Terminal submits copied text cells and color attributes.
  All application callbacks run inside their owning process.
  Image Viewer uses `libimage` in its own address space and draws scaled
  images into the same widget tiles.
  Music Player uses `libaudio` in userspace and sends at most 256
  stereo frames per syscall to a single-owner PCM audio stream. GUI timer
  events pace its playback without busy-waiting in the kernel. The audio
  stream is stopped when its process exits, even on a fault or kill.
  The userspace player grows its track table in groups of 16 up to 512
  WAV, Ogg, MP3 or FLAC tracks across twelve folders. Track storage and the
  current cover share the process arena. Local playlists and favorites
  use the `libmedia` reader. It controls pause, WAV/Vorbis/MP3/FLAC seek, volume and previous/next in
  ring 3. The compositor now coalesces pending timer and drag-motion
  events in a bounded queue so these do not displace interactive keys.
  Explorer implements navigation history, creation, no-overwrite rename,
  same-window drag-to-folder, deletion confirmation, and typed file
  clipboard data (one or more NUL-terminated paths). The libui file portal
  spawns `/system/bin/file_dialog.elf` on demand with one endpoint of a
  private message channel. The picker owns its window and exits on peer
  disconnect. On acceptance it passes a read-only shared selection; the
  caller checks the sender and copies names before unmapping. The caller
  retains responsibility for access and replacement decisions. Editor uses
  a separate text clipboard type, bounded
  operation history (128 edits, 8 KiB of changes), a page-backed gap buffer,
  mouse/Shift selection and conditional saving. A single edit larger than
  the history budget clears history. The arena grows to 256 KiB; larger
  documents or failed growth at open use read-only 4 KiB pages instead.
  The clipboard is a 2048-byte kernel-owned copy; user pointers are
  validated before any bytes cross the ABI.
  File copy/move syscalls use the same VFS protection as the text shell;
  recursive copy is bounded to 16 levels and streams in 1 KiB chunks.
  Settings runs one copy of the same ELF per named tool. The launcher,
  shell and desktop menus use the same argument keys. A launch without
  a key focuses the grid; reopening a key focuses its existing dialog.
  Fixed-size settings requests cover network status/manual IPv4, mouse
  speed, audio volume/mute, wallpaper and supported display modes. Values
  and user buffers are validated, but there is no per-app authorization for
  changing global settings yet. Its network diagnostics and DHCP request
  are currently synchronous and bounded; moving those operations to an
  asynchronous settings service remains work.
  Other clients can open the same raw PCM device with a fixed-width format
  (U8/S16, mono/stereo, 8–48 kHz). Each syscall validates and copies up to
  256 frames; the trusted audio boundary converts them to stereo S16
  before AC'97, HDA, AudioPCI, SB16 or USB Audio playback. HDA and AudioPCI
  use an eight-period cyclic buffer at 48 kHz (44.1 kHz on ES1370).
  A phase accumulator selects samples at the hardware rate; volume is
  applied as periods are filled. Input
  frames retire when the link position passes their period.
  `ciel_pcm_wait()` blocks only the owner process until
  a chosen queue threshold is reached, with wakeups from the kernel loop.
  There is no audio capture or virtual audio-device filesystem node yet.
  Terminal owns the PTY master, cell rendering, a 96-row history including
  the visible screen, selection, clipboard and resize. The VGA driver and
  Terminal build the same allocation-free decoder from `libraries/libc/vt.c`.
  It handles split ANSI sequences without importing user I/O into the kernel.
  The shell alone
  parses commands. Programs launched outside a terminal write to serial.

### 1.6 Dependency direction today

```
apps/                  -> libui -> libgfx -> libciel + libc
desktop/ (desktop.elf) -> libfont + libgfx -> libciel + libc -> /dev/display + IPC
system/{shell,coreutils,netutils}/ -> libciel + libc
libciel                -> sdk/include/uapi/ciel
kernel/main.c          -> service supervisor + kernel loop
kernel/tty/            -> channels + process scheduler
```

The desktop server and shell both use the public ABI (`sdk/include/uapi/ciel/`).
`system/commands.def` supplies command names to the catalog and help and
dispatch tables to the user programs.

### 1.7 Build and test

- GNU Make, host `gcc -m32`, host `ld`; NASM and `xorriso` for the ISO.
- Byte-reproducible kernel and ISO (`make verify-reproducible`).
- Host unit tests for the filesystem, shell parser, regex, ELF loader and media decoders
  (`make test`). ASan and UBSan are enabled when available.
- `build/ciel.iso` contains the production kernel and user software.
  `build/ciel-test.iso` adds a separate kernel entry object and self-test
  (`tests/kernel/`), BIOS menu selection and `/tests` ISO members.
  Both builds share the remaining objects.
- Headless QEMU scenarios with serial checks (`make check`, `tests/qemu/qemu_test.py`).
- Current memory acceptance in QEMU: 4 MiB boots the text console with
  Live commands; 8 MiB starts the desktop with ring-3 menu
  programs (VirtIO VGA, DISPI, SVGA II or automatic BIOS VBE, with F2-F7 overrides).
  Without a usable mode, boot continues in text.

### Memory policy

`kernel/mm/policy.c` selects the [memory profile](README.md#memory-profiles)
once after drivers, catalog and network startup. Boot uses the remaining
physical frames to choose a back buffer with a 3 MiB reserve. Without a
valid system root only the recovery monitor remains available.

Widget tiles and terminal cells are retained content and never get a second
decorated-window cache. The optional cache for other drawing paths is
disabled on compact systems and dropped on minimize. The compositor
repairs disjoint regions in stacking order, skipping the wallpaper and
lower windows when an opaque window covers the damage. Moving a clean
top window can preserve the overlap of a solid client region at its old
and new coordinates. The region comes from committed tiles, never from
unpublished updates or a framebuffer readback. Pending damage falls back
to drawing the whole moved window. The desktop back
buffer is presented once after composing windows, overlays and the cursor;
this is not a hardware page flip or a vertical blank guarantee.
Solid tiles share a BSP-owned slab of up to 32 colors, released on the
last reference. Additional colors use normal heap allocations. Surface
accounting charges logical bytes even for shared slots. During grip resize
the compositor scales committed tiles directly into clipped rows without
a full-size texture allocation. Text-cell clients keep live resize events.

The executable linker reuses a validated export view only during one PLT
pass. Read-only library pages that happen to be physically contiguous
can share a bounded read. Demand-loaded images queue their entry page
for first dispatch. The BSP can speculatively read one sequential page
after UI work when memory and deadlines permit. Reads themselves are
still synchronous; the filesystem never runs on secondary CPUs.

The heap starts with a 256 KiB arena and normally grows in increments
of at least 64 KiB. Both can fall back to smaller contiguous runs under
pressure. Empty arenas other than the bootstrap arena return to the PMM.
The desktop back buffer owns page frames directly, outside the heap.
The display layout hint
also checks current free frames and screen width when a client starts;
applications do not need to infer the profile from installed RAM.

In an 8 MiB headless QEMU run, sampling the physical allocator after
each step gave 3744 KiB free at the desktop, 3608 after opening Terminal,
3444 with `cat | grep error | head` waiting for input, 3596 after Ctrl+C,
and 3744 after closing Terminal. These deltas include lazy stack growth,
heap and cache effects. The three launches each consumed 40 KiB of frames
at spawn, before text faults; the three instances do not share their ELF
text simply because the file is multicall. Retaining separate shell and
utility images avoids loading the parser into every stage.

### Storage contract

**Objects and memory.** `kernel/fs/vfs.c` seeds and seals the RAM root.
`namespace.c` projects mounts, `lookup.c` resolves names, `permissions.c`
checks ancestry and aliases, and `node.c` owns lifetime and reclamation.
`mutation.c`, `copy.c` and `content.c` implement changes to the tree and
file contents. A `dentry_t` is an `fs_node_t`
with an embedded `vnode_t` (mount and driver identity). RAM names are
resident. On disk `fs_next` fills one borrowed entry per iterator;
`fs_lookup` caches only requested names. A disk entry returned by `fs_next`
is not a stable handle. Look it up before retaining it. The BSP trims
inactive entries after dispatch. EXT2 compares inode numbers within a
mount; FAT keeps the directory record separate from the first cluster,
which can change or be zero for empty files.

`fs_resolve` does not follow symbolic links in trusted paths such as
bundle members. `fs_walk` follows user links through normal namespace
lookups, relative to the link's parent or the VFS root. It allows 16
expansions and allocates one reusable path buffer only on encountering
a link. Rename, copy, readlink and removal do not follow the final name.
Directory enumeration exposes links without recursively visiting targets.

Process slots reference `file_t` objects. One open retains one name and
mount, access flags, a 64-bit offset and a chain cursor. `file_share`
shares that state, unlike another open. RAM unlink drops the namespace
entry, not the bytes of an open file. Disk drivers reject unlink while
that entry is open. Rename updates the held object, and cross-mount moves
return `FS_ERR_CROSSDEV`. File operations run on the BSP between user
slices, including append's end selection. There is no global I/O lock
or parallel VFS on APs. Polling disk I/O can delay UI work.

`fs_read_async` retains an open and buffers at most 16 KiB per request.
`fs_io_poll` advances one 1 KiB quantum or reports completion/cancellation;
the owner releases the request. Executables use a bounded ELF header table
(16 entries) and load validated segments directly into the 1 MiB executable
window, not a copy of the file. `kernel/proc/elf/cache.c` retains the
program headers and file reference, reading library segments directly into
shared or private pages. See [text faults and eviction](docs/live.md#memory).
RAM file contents, decoded
images, process mappings and catalog metadata must fit in available memory.
Pipeline memory depends on the live stages and rings, not file size.
CoreBox limits retained text for `sort`, `tail` and `grep` explicitly.
Explorer retains an open directory and one lookahead entry across
64-entry pages. Forward traversal is linear. It allocates one adjacent
page on demand; older backward jumps reopen and skip. Directory iterators
check the parent's revision before following a saved cursor. Changes in
unrelated directories do not invalidate it. Files uses a directory watch
to refresh the current page and invalidate adjacent cached pages. If a
watch cannot be allocated, navigation falls back to the global generation.

**Directory watches.** The VFS links a bounded queue to the watched
directory, not to a process. An open watch keeps the cached name resident
but does not pin the volume. A moved ancestor, removal or device detach
ends the watch before the cached node can disappear. Notifications wake
descriptor waiters on the BSP. The editor checks the open file's identity
and revision after a notification, including events from its own saves.

**Conditional saves.** `fs_replace` verifies the destination and revision
in one BSP dispatch. RAMFS reserves growth before mutation. Owned files
larger than 8 KiB use independent 4 KiB frames and a growable pointer
table. Read ranges with `fs_read_at`, not `fs_data`. EXT2 stages
and flushes a new file in the same directory, swaps the block maps while
retaining the destination inode and permissions, then removes the old
content and flushes metadata. No destination truncation precedes the data
write. Failure during a metadata commit can still require offline repair;
an error after publication does not prove the old bytes are current.
Unsupported backends reject replacement rather than emulate it by deletion.

**Devices.** ATA, AHCI, VirtIO and USB publish driver-owned physical disks
with `block_device_register`. Registration does not perform filesystem I/O.
The BSP calls `storage_discover` once before root selection. Partition views
belong to mounts, not the disk list. Removal unlinks a disk without freeing
the backing object while a mount can still reference it.
`block.c` bounds each 64-bit partition view before translation.
The round-robin cache starts with eight slots. After device discovery
it can grow to 32 or 128 slots, retaining existing entries. Writable
devices with a flush operation use lazy 4 KiB frames, with separate
valid and dirty sector masks. Other devices retain sector-sized buffers.
For ISO files of at least 32 KiB a sequential file cursor can recycle
the last sector it loaded. A cursor keeps only a slot number. A hit
requires the same disk and absolute LBA, and reuse for the next sector
requires that the slot still contains the preceding LBA on that disk.
Partition and parent use the same physical keys. Full-sector overwrites
skip the read. Direct multi-sector reads overlay dirty bytes, while raw
writes drain the device first. Under memory pressure, once a page is one
second old or when three quarters of the slots are dirty, the BSP writes back at most one page
per kernel loop, merging adjacent dirty sectors. Eviction also drains
the victim synchronously. A delayed write error remains visible to
subsequent writes and sync. Explicit barriers drain dirty pages before
the device flush; EXT2 still brackets updates with its on-disk dirty bit.
This is not a journal. The kernel reclaims clean buffers below 128 KiB
free physical memory. The block
layer accepts 512, 2048 (ATAPI) and 4096 bytes. ATA
PIO switches from LBA28 to LBA48 for requests beyond 128 GiB on
capable disks. USB mass storage uses READ CAPACITY(16) and READ/WRITE(16)
when 32-bit SCSI addressing is insufficient. AHCI issues one non-NCQ command at a time per
port. Each identified disk uses an 8 KiB DMA allocation for the command
list, received FIS, command table and a single-sector bounce buffer.
The ATA path uses LBA48 DMA and FLUSH CACHE EXT; ATAPI uses PACKET with
READ CAPACITY and READ(10). Controllers do not DMA directly into VFS buffers.
The transitional VirtIO driver handles one disk with 64-bit capacity.
It enables PCI I/O and bus mastering and uses the legacy split queue size
reported by the device (power of two, 4-1024 entries). It submits one
descriptor chain at a time. On coherent x86 DMA, release publishes the
available index, a full fence precedes the port notification, and acquire
polling precedes reading the used entry, status and data. A timeout or
wrong completion takes the disk offline. The storage suite reads the same
FAT16 image with 8 and 1024 entries, plus a writable EXT2 profile on the
default queue. Modern-only VirtIO PCI is not supported.

`partition.c` retains occupied spans, including EBR sectors, until ranges,
overlaps and cycles have been checked. GPT 1.0 uses the protective MBR,
92-byte header and 128-byte chunks for the entry CRC. It falls back to
the last-LBA copy on primary corruption or I/O failure. Hybrid MBRs and
divergent valid GPT copies are rejected, never repaired. GUIDs and serials can be cloned. The
mount owns its view, not a pointer into the scanner. The display label,
GPT name (non-ASCII replaced for display), serial or signature-derived
suffix and final numeric disambiguator are naming hints only.

`storage_unmount` refuses active references and requires a successful sync
before normal detach. `block_remove` instead takes a device offline and
invalidates its cache. Pending I/O fails and the BSP detaches the external
mount after the last close. USB root ports are polled every 250 ms; PCI
SDHCI and IDE/AHCI optical drives poll every 500 ms. The trusted prompt
binds a decision to a new registration, not a reusable device name.
Only an administrator may approve or configure hot mounts. Insertions
never enable writes. Removing the selected profile does not silently
redirect writes to RAM.

Diskman builds and validates managed primary MBR or GPT layouts and FAT16,
FAT32, exFAT, EXT2, EXT4 or NTFS metadata in ring 3, publishing sector zero last. GPT
updates validate both headers and both arrays, write the backup first,
and reserve a 16 KiB process arena for the 128 entries. A recovered or
foreign table is not editable. The shared EXT2/EXT4
formatter uses 4 KiB blocks and 128-byte inodes. It streams 128 group
descriptors per page into the primary table and sparse backups (group 1
and powers of 3, 5 and 7), reusing the same page for bitmaps. After
publication it matches the new partition by device registration, offset
and size before requesting a read-only mount. The kernel owns device
registration, protected-media checks, bounded sector transfers, flushes,
partition re-scans and VFS operations. Consent belongs to the process;
only multi-call operations reserve a physical disk. The BSP serializes
single-call mount changes. Exiting releases any reservation and private
copy state. The disk holding the system root or
a recognized profile is protected as a whole. The grant permits changes
to **any** eligible external disk, so it is not a sandbox for Diskman itself.

Installer and Updater use the same consent dialog but not Diskman's raw
disk authority. `kernel/fs/install.c` checks the Live ISO, extracts its
managed directories into the chosen root and writes a minimal
[Boot partition](docs/live.md#bios-disk-layout). Only Installer can use
the root formatters, bounded to the new root. Updater changes the factory
files and boot code of an offline installation without reformatting.

`kernel/fs/mount_rules.c` stores up to 16 records in `.ciel-mounts` at
the unprojected profile root or in a private RAMFS directory. Records are
two NUL-terminated fields (40 bytes for the identity and 32 for the mount
name). EXT2/EXT4 UUIDs and FAT, exFAT or NTFS serials identify volumes.
For eligible volumes without those IDs the fallback is a GPT partition GUID
or MBR signature plus start LBA. These identify media; they do not prove
authenticity. Missing, malformed, conflicting or duplicate matches never
replace other mounts. Policy is limited to names under `/volumes`, not
arbitrary destinations, execution or automatic write access.

**USB.** `drivers/usb/usb.c` selects a supported HID or SCSI BOT interface
or defers network and audio setup to modules. UHCI and OHCI can also enumerate
one level of full-speed hubs. Up to four BOT transports own independent command tags,
locks and block identities. `SYNCHRONIZE CACHE` supplies the write barrier.
A removed slot cannot be reused until its mount references drain. HID interrupt IN data
feeds the keyboard layout and mouse event queues shared with PS/2.
The BSP collects completed reports without waiting for input. UHCI uses
frame-list TDs; OHCI uses an HCCA and endpoint lists; EHCI uses high-speed periodic and asynchronous QHs and
hands slow ports to companions. xHCI uses per-slot endpoint rings and
dispatches HID completions even while waiting for a bulk or command event.
Disconnect takes the endpoint offline. xHCI releases DMA after Disable Slot
completes. UHCI and EHCI keep their base schedules for the life of the boot.
UHCI can prepend a removable ring of isochronous OUT descriptors. The
UAC1 queue accounts for source frames per completed packet; unplugging
invalidates the PCM owner before the next device can open the queue.

**Ethernet.** The IPv4 stack calls `ethernet_backend_t` through
`kernel/net/backend.c`. A working e1000 takes precedence. The module
index orders remaining probes, including USB network preloads after
PCI adapters. A carrier change or USB removal wakes the network worker
to discard the old lease and neighbor state. PCnet uses 32-bit DMA
descriptors, eight RX and four TX buffers, and polled completion. DHCP
retries within a three-second window per step, including when a virtual
link is still connecting. The worker remains available for later manual
configuration even if no lease was obtained during boot.
RTL8139 uses an 8 KiB receive ring with spill space and four TX addresses.
RTL8168/8169 use separate RX/TX descriptor rings with explicit ownership
transfer. These latter devices still need physical PHY and MAC validation.

**Writers and recovery.** `storage.c` probes UDF, ISO 9660, FAT, exFAT, NTFS and the
shared EXT2/EXT4 backend. Discovered
volumes start read-only. The internal writable probe requires write and
flush operations. FAT16/32 use mirrored tables, a per-open chain cursor
with cycle detection, fixed FAT16 root capacity, and UTF-16 VFAT slots
plus generated 8.3 aliases. The size field tops out at 4 GiB minus one.
Names must fit 63 UTF-8 bytes, with ASCII case folding; longer VFAT names
remain accessible by alias. New clusters are zeroed before linking, data
precedes length publication, and shrink publishes the shorter length before
freeing the tail. FAT32 updates the primary FSInfo hints when recognized.

EXT2 supports revision 1, 1/2/4 KiB blocks, 128/256-byte inodes, directory
file types, sparse files, direct through triple-indirect addressing and
regular-file hard links. Symbolic links use the native inode payload below
60 bytes and a data block for longer Ciel paths. Block numbers and allocated sector counts remain
32-bit. `large_file` is required above 2 GiB. The feature masks allow
`ext_attr`, `resize_inode`, `dir_index`, `sparse_super` and `large_file`,
but not actual indexed directories, external attributes, extents
or journals. Unsupported entries can stop iteration. The allocator updates
bitmaps and group/superblock counts and initializes blocks before publishing
references. Mutations first clear and flush the clean bit; sync flushes
updates before restoring it. A dirty volume cannot become writable.
These orders reduce risk, not guarantee atomicity: interruption during
rename, allocation or truncation can leave stale counts, duplicate names
or lost blocks. Use offline `fsck.fat -n` or `e2fsck -fn` after an unclean
stop. There is no automatic repair or formatting.

exFAT uses FatFs R0.16 on a partition-scoped block adapter, separate from
the original FAT driver. It uses one filesystem window per mount, UTF-8
names, 64-bit sizes and 64-bit LBAs. It resolves projected system and
user paths back to their physical volume paths. Staged saves exchange
names with rollback on errors, not a journal. The kernel validates boot checksums and geometry
and maintains the volume dirty flag. The formatter builds only a filesystem
inside the approved partition; the kernel does not link the formatter.
Ten logical drives, one FAT, a contiguous bitmap and 512-byte sectors are
supported. The adapter zero-fills reads past ValidDataLength and initializes
gaps before extending that prefix. TexFAT is not supported.

EXT4 reads initialized extents through depth five. Diskman's journaled
profile may promote four inline extents to one external leaf (340 runs),
then collapse it on truncate. Journal-free writes remain inline only.
On volumes of at least 16 MiB the formatter creates inode 8 with a contiguous
4 MiB JBD2 journal. `jbd.c` stages at most 32 blocks per transaction, including
file data. It flushes the descriptor and escaped blocks, marks recovery,
publishes the log start, flushes the commit, checkpoints the home blocks and
then clears the log and recovery flag. Read-only discovery overlays a pending
commit without writing. Only the classic single-transaction 4 KiB layout
is supported, not wrapped logs, revokes, checksummed tags or external journals.
Clean Linux layouts with 64bit descriptors, flex_bg or metadata_csum are
read-only. Block numbers must fit in 32 bits. CRC32C covers the superblock,
group descriptors and inodes, not directory or extent blocks. Standalone
installations use one EXT2, journaled EXT4, FAT16/32, exFAT or managed NTFS mount for
the sealed system and writable profile.

The NTFS driver validates multi-sector fixups, reads MFT
records via data runs, and enumerates `$I30` keys in the root and allocated
index blocks selected by the bitmap. It does not scan unlinked records.
It supports 1 KiB records, 4 KiB index blocks and up to 16 MiB of index
allocation per directory. Attribute lists and advanced streams are not
supported. Foreign volumes are read-only; Windows `$LogFile` is never
replayed. Diskman uses constant metadata from `tools/ntfs_seed.py` (no
bootstrap code or host volume) and generates the VBR, serial, geometry,
allocation map, label, mirrors and logs at format time. Regenerate the
committed tables with `python3 tools/ntfs_seed.py > apps/diskman/ntfs_seed.h`.
The managed writer checks the fixed layout, record shapes, allocations and
log state before enabling writes. `CIEL-NTFS-2` allocates records 64
through 4095, one contiguous run per file and up to 12 `$I30` blocks per
subdirectory. Structural edits repack sorted keys and separators in the
redo transaction; ordinary writes update the existing key. The volume
root keeps its original fixed index. V1 volumes retain 256 total records
and single leaves. Foreign layouts are never upgraded automatically.
The root's named `$Ciel` stream stores up to sixteen 4 KiB redo pages and
a checksummed commit sector. Ciel flushes the pages before publishing the
commit, marks both volume records dirty during checkpoint, and clears the
commit after a successful flush. Replaying a transaction is idempotent;
read-only mounts use an overlay. This protocol is not Windows journal support.

Optical UDF reads validate descriptor tags, CRCs and partition bounds.
The supported subset uses one physical partition, short or long allocation
descriptors or embedded data, FE/EFE file entries and CS0 names. There is
no VAT, sparing, metadata partition, allocation continuation or UDF writer.

**Profile selection.** `tools/create_data.py` provisions a new regular file,
by default 32 MiB. `--live` explicitly requests legacy `CIEL-DATA-1` plus
LF and the four profile roots. `make data-iso DATA_UUID=...` embeds the
UUID as `ciel.data=`. `installed-iso` uses `ciel.auth=` and requires
`CIEL-DATA-2` plus LF, with a persistent `/shared` as well. Only a
unique eligible EXT2 mount with matching marker and directory layout is
projected, before catalog discovery. Its original `/volumes` name disappears.
`/apps` merges managed
disk bundles with immutable factory directories, preferring factory names.
Multi-link files on this profile are not writable through aliases. No boot
copies factory content over user changes. An unusable selected profile
stops startup. See [setup](docs/guide.md#storage).

**Accounts.** The v2 volume root is private to the kernel. `.ciel-accounts`
contains up to 32 little-endian 92-byte UID/GID, username, display-name
and flags records. `.ciel-auth` is a separate ordered array of matching
UIDs, 16-byte salts and 32-byte verifiers. First-boot setup uses the kernel
RNG for the salt or, without it, a digest of volume identity, account and
timing information for uniqueness. The format fixes PBKDF2
HMAC-SHA256 at 600,000 rounds. The host uses `secrets` and `hashlib`; the
kernel reuses the module SHA-256 primitive and checks fixed-length results
without early exit. The boot console does not echo passwords. Failed
attempts back off to 16 seconds. Account volumes are hidden from Live
sessions. Only public records can be enumerated by ring 3. The graphical
login runs before the desktop and uses a pinned verifier thread while
the input loop continues. A passwordless account has a normal verifier
for the empty string. Optional public hints in `~/.config/login.tip`
are read on failure from the selected home before namespace projection.
Live uses a separate public demo credential and never consults these records.

There is one active login at a time. Confirming Log Out syncs storage
and returns the desktop loop to the BSP. It tears down all processes,
releases idle libraries and clears the clipboard before replacing the
installed home projection. A new authenticated login and successful
catalog refresh are required before desktop dispatch resumes. The Live
account keeps its RAM-backed files until power-off.
Each process inherits a reference to its
immutable account; new sessions get an environment projection. Only the
selected `/users/<name>` is linked into the public tree. `/shared` is
writable by both groups; global `/config` and `/data` are read-only for
`users` (101), writable for `admins` (100). These are namespace policies,
not general per-inode ownership, app sandboxes or concurrent logins.
The system and profile images must be trusted; selectors are not signatures.

`make storage-test` exercises the above on disposable images. The host
streams a synthetic 16 MiB FAT file and enumerates 4096 entries with only
the mount and one looked-up name resident, and writes beyond 4 GiB in a
sparse EXT2 file. The 8 MiB QEMU scenarios stream 12 MiB and launch a sparse
ELF larger than guest RAM across an ATA-to-VirtIO reboot. These checks do
not establish that every application or arbitrary filesystem fits in 4 MiB.

---

## 2. Target architecture

### 2.1 Goals

- A kernel that boots to a usable **text-mode system** by itself: console,
  TTY, shell, core utilities.
- The **desktop is optional**: a normal userspace program that can be started
  at boot or later from a TTY, and can crash or exit without taking the
  system down.
- A stable **syscall ABI** and a libc, so third-party software can be ported.
- Everything stays in one repository and builds into one image.

### 2.2 Target platforms

| Target | CPU | Memory model | Status |
|--------|-----|--------------|--------|
| PC, 32-bit | Pentium or newer | MMU, paging | Existing, kept |
| PC, 64-bit | x86_64 | MMU, 4-level paging | Deferred |

Ciel targets PCs. The 32-bit build uses the i386 ELF ABI and a Pentium
instruction baseline, not the original 80386. All supported machines need
an MMU with PSE, CPUID and x87. The 4-16 MiB goal is a RAM budget, not a
separate platform or a requirement to support CPUs without paging.

### 2.3 Layering

```
+---------------------------------------------------------------+
| apps/            GUI applications (clients of the desktop)    |
+------------------------------+--------------------------------+
| desktop/                     | system/shell, system/coreutils |
| compositor + shell UI        | text shell, core utilities     |
| (optional process)           |                                |
+------------------------------+--------------------------------+
| libraries/  libc, libciel, libgfx, libui, libimage, libaudio  |
+---------------------------------------------------------------+
| system/init     PID 1: mounts, services, getty / desktop      |
+======================= syscall boundary ======================+
| kernel/  syscall, proc, sched, mm, fs (VFS), net, ipc, tty    |
|          drivers/, arch/                                      |
+---------------------------------------------------------------+
```

Dependency rule: arrows only point down. The kernel must build and boot with
`desktop/`, `apps/` and `libraries/` deleted from the tree.

### 2.4 Kernel

- **Privilege and memory**: unprivileged
  mode for all non-kernel code, a TSS per CPU on x86, per-process page
  tables, kernel mapped in the higher half, copy-in/copy-out
  validation for every user pointer.
- **Processes** (`kernel/proc/`): address space, file descriptor table,
  credentials, working directory, parent/child, exit status. ELF loading by
  `exec` into a fresh address space; no fixed link slots.
- **Scheduler** (`kernel/sched/`): per-CPU run queues and an idle thread, with
  no dependency on any UI loop.
- **Syscalls** (`kernel/syscall/`, `sdk/include/uapi/`): numbered entry
  points, integer handles/file descriptors only, no kernel pointers or kernel
  struct layouts exposed. Userspace includes ABI headers from the SDK.
- **VFS** (`kernel/fs/`): vnode/inode operations, mount table, open file
  objects with offsets, page-granular reads instead of whole-file buffers,
  writable on-disk filesystem, `devfs` for device nodes.
- **TTY** (`kernel/tty/`): line discipline, virtual terminals, a console that
  renders on VGA text or on the framebuffer, pseudo-terminals for terminal
  emulators.
- **IPC** (`kernel/ipc/`): pipes, local sockets or message channels, shared
  memory, and a wait primitive (`poll`-like) over all of them.
- **Drivers** (`kernel/drivers/<class>/`): grouped by device class, not by
  CPU architecture. `kernel/arch/<arch>/` keeps only CPU and platform
  bring-up, and each architecture selects the drivers it builds in
  `kernel/arch/<arch>/drivers.mk`. Drivers reach hardware through
  arch-neutral accessors (MMIO, BAR access, IRQ registration), never through
  x86 port I/O directly.
- **Network** (`kernel/net/`): socket layer exposed through file descriptors.

### 2.5 Userspace base system

- Target source ports, not Linux binary emulation. Standard C and POSIX
  functions belong in `libraries/libc/` and call the native kernel ABI.
  Keep Ciel-specific APIs in `libraries/libciel/` and startup in `sdk/crt/`.
- Add PID 1 in `system/init/` to choose between a getty and the desktop.
- Keep the shell, local multicall utilities and network commands independent.

### 2.6 Desktop as an optional process

`desktop/` stays a top-level source directory and becomes a standalone
system binary. It owns the display only while it runs.

```
            +-----------+   IPC channel + shared-memory buffers   +---------+
            |  desktop  | <-------------------------------------> |  app    |
            | compositor|   (create window, damage, input events) | (client)|
            +-----+-----+                                         +----+----+
                  |                                                    |
   /dev/fb0 (mmap)|  /dev/input/*  VT switch                 libraries/libui
                  v                                          libraries/libgfx
            +-------------------- kernel --------------------+
```

What the kernel provides to it:

| Need                         | Kernel interface                               |
|------------------------------|------------------------------------------------|
| Pixels                       | framebuffer device, mappable into the process  |
| Keyboard and mouse           | input event devices                            |
| Talking to client apps       | IPC channel + shared memory                    |
| Taking and releasing display | virtual terminal switch                        |
| Audio                        | audio device node                              |

| Current responsibility | Target |
|------------------------|--------|
| `desktop/window_manager/` and `desktop/shell/` | Standalone desktop process |
| `desktop/compositor/` | Trusted decoration and compositing in the desktop process |
| `kernel/gfx/` | Minimal console renderer and framebuffer device |
| `desktop/launcher/` | Query the system catalog through the client ABI |
| `apps/` and `libraries/libui/` | Clients of the desktop IPC protocol |

Boot modes:

- `ciel.mode=text` (kernel command line, or init configuration): init starts
  a getty and the shell on the console. No graphics code runs.
- `ciel.mode=desktop`: init starts the desktop process.
- From a text session, running `desktop` starts it on demand; exiting it
  returns to the TTY.

### 2.7 Third-party software

- `toolchain/`: scripts that build the cross binutils/GCC and assemble a
  sysroot (libc headers and libraries) for the Ciel target.
- `ports/`: one directory per ported package with its fetch, patch and build
  recipe, built against the sysroot.
- `third_party/`: vendored single-file libraries used by `libraries/`.

---

## 3. Repository layout

Only implemented components have directories. Future ports and services
appear in the target design above. The source tree and the installed
filesystem have different layouts.

```
boot/
  common/             boot information shared with the kernel
  bios/               El Torito loader and image builder
  uefi/               x64 EFI application, FAT12 ESP and i386 transition
kernel/
  arch/x86/           entry, linker script, CPU, paging, interrupts and SMP
  core/               boot services, logging, locks and timers
  drivers/            hardware by device class
  fs/                 VFS, ramfs, FAT, EXT2, block storage and archive reader
  gfx/                framebuffer and kernel drawing primitives
  include/            kernel-private interfaces
  lib/                kernel string and formatting routines
  mm/                 heap and DMA
  net/                network stack
  proc/               ELF loading, dynamic linking and process lifecycle
  sched/              kernel threads, synchronization and event loop
  syscall/            syscall dispatch and user buffer validation
  tty/                text console
system/
  shell/              ring-3 shell, line editor, parser and jobs
  coreutils/          CoreBox local multicall tools
  netutils/           separate network command front end
desktop/
  compositor/         damaged regions, frame presentation, cursor and icons
  launcher/           application icon presentation
  session/            startup, frame pacing and shutdown
  shell/              input, wallpaper, overlays, menus and taskbar
  window_manager/     windows and process-owned surfaces
  include/            trusted desktop interfaces
apps/<dir>/           main.c and manifest for one installed bundle
libraries/
  libc/               freestanding string, UTF-8 and memory functions
  libciel/            Ciel API and architecture-specific syscall wrappers
  libgfx/             tile drawing, font rendering and icon cache
  libui/              text-cell UI, widget layout, events and signals
  libtext/            gap buffer, sparse line index, selection and undo history
  libimage/           image API and BMP, PNG/JPEG and WebP providers
  libaudio/           automatic audio selection and compatibility API
  codecs/             independent WAV, Vorbis, MP3 and FLAC providers
  libcrypto/          kernel random API, SHA-2, HMAC, KDFs, AEAD and TPM key sealing
  libtls/             verified Mbed TLS client, CA roots and minimal BearSSL client
  libhttp/            streaming HTTP and HTTPS with response callbacks
  media/              provider index, direct decoders, track tags, pictures and playlists
sdk/
  include/uapi/       public headers shared with the kernel
  crt/                process entry, constructors and destructors
  linker/             per-architecture program layout
  examples/           hello and PCM examples
rootfs/               initial text files available without the initrd
resources/            shared font, icon atlas, BMPs and wallpaper
third_party/          upstream software, artwork and notices
tests/
  host/               native unit tests and adapters
  kernel/             boot-time self-test
  userspace/          ring-3 probes and loader fixture libraries
  qemu/               VM scenarios, keyboard input and serial checks
tools/                development and image-building helpers
docs/                 development guides
```

See [Building Ciel programs](docs/programs.md) for the source-to-image
mapping and incremental build targets.
