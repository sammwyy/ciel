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

The text shell and desktop still run in ring 0 with the kernel. Programs
run in ring 3 through a command, an explicit ELF path or the desktop menu.
The boot processor can run up to eight jobs. PIT preemption keeps the
console responsive when a user program loops. They have console I/O and filesystem access
through private integer descriptors; writable files are limited to ramfs.
User programs can create child processes with `spawn` and wait for their
exit without blocking the boot processor.

| Property            | Today                                                        |
|---------------------|--------------------------------------------------------------|
| CPU target          | i386 (`-m32`), protected mode                                |
| Boot                | Ciel El Torito loader, BIOS only, VGA text console at handoff |
| Privilege           | Kernel/shell/desktop ring 0; executable apps ring 3          |
| Paging              | Supervisor identity map (PSE); 4 KiB user pages per process  |
| Memory isolation    | Ring-3 programs cannot access the kernel or each other       |
| Processes           | Eight slots, distinct address spaces and kernel stacks; BSP-only scheduling |
| Threads             | Kernel threads, `THREAD_MAX` = 32, 16 KiB stacks             |
| SMP                 | APs brought up via ACPI MADT + LAPIC INIT/SIPI               |
| Interrupts          | 8259 PIC, PIT timer                                          |
| Syscalls            | `int 0x80`: I/O, ramfs, process lifecycle and listing, GUI handles/events/surfaces/theme/icons, sysinfo and load counters, keyboard ioctl, PCM audio |
| Filesystem          | In-memory node tree; FAT16/FAT32 imported read-only          |
| Network             | Polling Ethernet/ARP/IPv4/ICMP/UDP/TCP/DHCP/DNS in the kernel |
| Graphics            | Bochs/QEMU DISPI only, software framebuffer in the kernel    |

### 1.2 Boot flow

```
Ciel BIOS loader (boot/bios/loader.asm, El Torito boot image)
  -> BIOS E820 memory map, optional initrd, ACPI RSDP -> boot_info_t v1
  -> load kernel at 1 MiB, enter 32-bit protected mode
  -> kernel/arch/x86/boot.S     _start, 64 KiB boot stack
  -> kernel/main.c kmain()
       serial, VGA text console
       GDT, IDT, PIC, FPU/SSE, identity paging, PIT, RTC
       PMM (reserves the initrd), heap
       async pool, event bus, threads, timers, driver model
       SMP bring-up
       PS/2 keyboard + mouse, ATA PIO, ramfs root, FAT mounts
       import_userland(): import root-relative files, seal managed trees
       catalog_refresh(): index manifests before selecting either shell
       PCI scan, driver binding (e1000, virtio-blk, AC'97), UHCI, network + DHCP
       if ciel.mode=text: tty_start(); kernel_loop_run(tty_step)
       desktop command resumes kmain
       try gfx_init(1024x768, 800x600, 640x480)
       if no supported mode or not enough RAM: tty_start(); kernel_loop_run(tty_step)
       otherwise: VGA text disabled; desktop_start(); kernel_loop_run(desktop_step)
```

The text console runs the existing in-kernel shell without the graphics
device. `desktop` leaves the console and enters the desktop; it cannot
return to the console. Neither shell nor desktop is a userspace process yet.
From the VGA text console, `run` loads a validated ELF32 into a fresh
address space, copies arguments onto the user stack, assigns a PID and
returns to the prompt. Each process has a 16 KiB kernel stack for its
BSP TSS transitions. Its mapped pages and open-file snapshots are freed on
exit; `jobs` can inspect a root job's status until `reap` collects it or a
full table reuses an exited slot. Child exit statuses stay available to
their parent until `wait` collects them. A waiting parent is BLOCKED and
wakes when the child exits or is killed. Parent exit orphans its children
to the kernel job table. User faults terminate only the affected process.
`int 0x80` validates mapped user
buffers, copies pathnames into the kernel and reads file data through a
kernel bounce buffer. A keyboard read parks the calling process in BLOCKED
state and saves its syscall frame. A key wakes the process and completes
the read without blocking the kernel. The TTY forwards input to the reader
until it exits or Ctrl+C cancels it.
Floating-point instructions trap until per-process FPU state exists.

### 1.3 Kernel subsystems

| Area        | Location                              | Notes |
|-------------|---------------------------------------|-------|
| Arch        | `kernel/arch/x86/`                    | boot stub, GDT, IDT, ISR stubs, PIC, PIT, RTC, CPUID, paging, PMM, ACPI, LAPIC, SMP trampoline, context switch |
| Core        | `kernel/core/`                        | spinlocks, async state machines, timers, event bus, driver model, logging, panic |
| Scheduling  | `kernel/sched/`                       | kernel loop, threads, mutexes/events |
| Loader      | `kernel/proc/`                        | ELF32 loader and dynamic linker, asynchronous process lifecycle |
| Syscalls    | `kernel/syscall/`, `sdk/include/uapi/ciel/` | `int 0x80` ABI, user pointer validation |
| TTY         | `kernel/tty/`                         | text console and keyboard input |
| Memory      | `kernel/mm/`                          | first-fit coalescing heap, DMA buffers |
| Drivers     | `kernel/drivers/<class>/`             | serial, VGA text, PCI, DISPI, PS/2 keyboard/mouse, ATA PIO, virtio-blk, e1000, UHCI, USB mass storage, AC'97, PC speaker |
| Filesystem  | `kernel/fs/`                          | ramfs node tree, path helpers, block layer, MBR, FAT16, FAT32, ustar reader, async whole-file reads |
| Network     | `kernel/net/`                         | Ethernet through TCP, DHCP, DNS, async jobs |
| Graphics    | `kernel/gfx/`                         | back buffer, dirty-region present, primitives, clipping, 8x16 font |
| Shell       | `system/shell/`                          | streams, parser, execution engine, built-in commands, regex |
| Lib         | `kernel/lib/`                         | freestanding `string` and `printf` |

### 1.4 Scheduling

Kernel threads have private stacks and are preemptible from the PIT. On the
boot processor, `kernel/sched/loop.c` owns the idle loop and pumps bounded
audio, bus, async, thread, process, filesystem and timer work before calling
an optional UI tick. `tty_step()` and `desktop_step()` handle only their
respective input and display state; the same loop advances workers when no
UI callback is installed. The boot flow changes from text to graphics by
returning from the text loop and starting the desktop loop.

- The loop calls `process_schedule()` for one READY ring-3 job at a time
  for at most 5 ms. PIT interrupts save the user register frame and resume
  the kernel loop; a syscall that reaches the deadline also yields before
  returning to ring 3. Each job retains its address space and kernel stack
  across slices. Jobs cannot run on application processors.
- On application processors, `smp.c:ap_entry()` loops on `thread_run(4)`.
- The BSP can preempt ring-3 jobs while an AP runs kernel workers; APs do not
  enter ring 3 until they have their own TSS and privilege-transition stack.
- PIT preemption can transfer control to another worker before `thread_run()`
  resumes; its pending state is committed for the worker that actually
  returned to the scheduler.
- `thread_spawn_pinned()` restricts a thread to the boot processor because the
  filesystem and network stack have no SMP-safe locking.

The loop still uses budgeted pull scheduling on the BSP, not per-CPU run
queues. Trusted kernel UI callbacks remain ring 0: one that never returns
can still stall this loop.

### 1.5 Desktop, libraries and applications

- `desktop/` supplies window management, the graphical launcher, the taskbar,
  the start menu and the event loop. Its code links into the kernel.
- `apps/`, `system/coreutils/`, `sdk/examples/` and `tests/userspace/` supply
  separate ELF32 programs. The linker uses the SDK startup object for
  programs that define `main`. Low-level examples and probes can supply
  their own `_start`.
- `libraries/libimage/bmp.c` and `libraries/libaudio/wav.c` build the shared
  libraries used by the viewer and player. The additional format decoders
  under each library's `decoders/` still depend on kernel services. Only
  the host tests build them, with adapters from `tests/host/shim.c`.
- `kernel/proc/dynlink.c` follows bounded ELF32 `DT_NEEDED` chains,
  applies `R_386_RELATIVE`, `R_386_32`, `R_386_GLOB_DAT` and
  `R_386_JUMP_SLOT` only to private writable pages, and offers
  `dlopen`/`dlsym`/`dlvsym`. SysV `DT_HASH` and bounded GNU `DT_GNU_HASH` tables
  support eager symbol lookup. Cyclic dependencies, invalid hash tables
  and invalid relocation targets fail
  loading. At most twelve ET_DYN objects occupy distinct page-aligned
  regions sized to their load segments. The first-fit allocator confines
  them to the space between the executable and TLS/stack, rejecting
  overlaps or objects that cannot fit; there is no per-object 64 KiB cap.
  `kernel/arch/x86/paging.c` maps their cached read-only physical frames
  into each process and gives each process private writable pages.
  A cache slot identifies the resolved file, not its SONAME. Private
  `lib/` precedes `/system/lib` except for reserved system names. Neither
  the current directory nor other installations participate. The loader validates
  `DT_INIT`/`DT_INIT_ARRAY` and queues at most 32 user entry points per
  process. `crt0` and the `libciel` loader wrapper consume that queue in ring 3
  after relocation and dependency initialization. `dlclose` counts direct
  opens and retains the dependency closure of all active handles and
  executable `DT_NEEDED` roots. Once unreachable, a library's private pages
  are unmapped and freed. Unused archive-backed frames may be reused or
  evicted; editable files leave the cache before their bundle is unpinned.
  `DT_FINI` and `DT_FINI_ARRAY` callbacks are validated and invoked by
  `libciel` in ring 3, in reverse dependency order on clean exit or before
  `dlclose` unmaps a library. Faults and kills skip destructors.
  ELF32 i386 TLS uses a private process page, a `%gs` segment with
  per-module bounds in its thread control block, and bounded `PT_TLS`
  templates. The loader handles `R_386_TLS_TPOFF`, `R_386_TLS_DTPMOD32`
  and `R_386_TLS_DTPOFF32`, including symbols imported from a dependency.
  The ring-3 `libcielrt.so` implements the i386 `___tls_get_addr` entry.
  `dlsym` returns process-local pointers for exported TLS. Bounded ELF
  `DT_VERSYM`/`DT_VERDEF`/`DT_VERNEED` records select matching symbol
  definitions for imports, including transitive libraries; `dlvsym`
  selects a specific export and `dlsym` skips nondefault versions.
  Multiple user threads per process, weak-version fallbacks and lazy
  binding remain unsupported.
- The initrd is root-relative ustar. Only regular members under `system/`,
  `apps/` and `tests/` are considered. Checksums, bounds, component syntax
  and create-only installation protect the embedded seed files. File contents
  borrow the reserved module rather than duplicating it on the heap.
  With no module the profile, writable areas and `/system/docs` still exist.
- `kernel/fs/ramfs.c` seals `/system`, `/apps`, `/volumes` and the test tree.
  Mutations check the resolved ancestry, including both ends of moves.
  FAT imports build a detached tree and publish it read-only under `/volumes`.
  A mount owns its partition view; FAT serial, display label and mount name
  are separate. The MBR signature and partition offset are fallback hints.
  Serial numbers and labels can be missing or duplicated, not permanent IDs.
- `kernel/fs/catalog.c` indexes direct `.app` children of `/apps` and
  `~/.apps` in text and graphical sessions. Each record owns one tokenized
  manifest, its path and export records. Discovery probes ELF headers only.
  `refresh` builds a replacement index before releasing the old one. The
  desktop rebuilds menus and shortcuts on generation changes. Launch checks
  the manifest revision and re-resolves the target, not a cached node pointer.
  See [the manifest and resolution rules](docs/programs.md#manifest).
- `process_spawn()` receives a resolved file, a working directory and
  arguments. The bundle ancestor determines identity and library search;
  `argv[0]` cannot select either. A running process pins its bundle against
  mutation and carries its own ID and executable basename across refreshes.
  Non-root working directories are copied on demand. Explicit paths also
  run standalone ELF files from ramfs or a read-only volume. All entry
  points use the same ring-3 loader.
- The `legacy-native-apps` tag preserves the former fixed-slot apps and
  their function-pointer ABI. The current kernel reserves no app arena.
- The trusted compositor offers one window handle per process, text-cell
  frame submission (bounded copy-in) and blocking keyboard/mouse/resize/close
  events. The process table wakes only the blocked owner of a window.
  It also accepts one bounded XRGB8888 surface per window, configured against
  the current client rectangle and updated with validated, copied 64x64
  tiles. The 800x600 surface cap bounds per-window kernel memory to about
  1.83 MiB; 8 MiB clients choose smaller initial windows, and resizing
  preserves the previous surface when allocation fails. The widget library
  retries initial window creation at smaller sizes if a first surface cannot
  be allocated. The compositor
  supplies a size-negotiated semantic palette (old 40-byte callers only
  receive that many bytes). `libraries/libui/widgets.c` handles layout,
  controls, signals and paint callbacks. `libraries/libgfx/` draws into
  the current tile and fetches icons from `resources/icons/atlas.bin`
  through `CIEL_SYS_ICON`. Terminal uses the text-cell UI in `libui`.
  All application callbacks run inside their owning process.
  Image Viewer decodes BMP in its own address space and submits a validated, copied pixel
  surface (at most 320x192); the compositor owns the resulting buffer.
  Media Player decodes standard PCM WAV in userspace and sends at most 256
  stereo frames per syscall to a single-owner PCM audio stream. GUI timer
  events pace its playback without busy-waiting in the kernel. The audio
  stream is stopped when its process exits, even on a fault or kill.
  The userspace player indexes up to twelve WAV files beside the opened
  track and controls pause, seek, volume, and previous/next entirely in
  ring 3. The compositor now coalesces pending timer and drag-motion
  events in a bounded queue so these do not displace interactive keys.
  Explorer implements navigation history, creation, no-overwrite rename,
  same-window drag-to-folder, deletion confirmation, and typed file
  clipboard data. Editor uses a separate text clipboard type, bounded
  document snapshots for undo/redo, mouse/Shift selection and saving.
  The clipboard is a 2048-byte kernel-owned copy; user pointers are
  validated before any bytes cross the ABI.
  File copy/move syscalls use the same VFS protection as the text shell;
  recursive copy is bounded to 128 nodes, 16 levels and 256 KiB, and
  FAT-backed source bytes can be read in chunks rather than cached whole.
  Control Panel uses fixed-size settings requests for network status/manual
  IPv4, audio volume/mute, wallpaper and supported display modes. Values
  and user buffers are validated, but there is no per-app authorization for
  changing global settings yet. Its network diagnostics and DHCP request
  are currently synchronous and bounded; moving those operations to an
  asynchronous settings service remains work.
  Other clients can open the same raw PCM device with a fixed-width format
  (U8/S16, mono/stereo, 8–48 kHz). Each syscall validates and copies up to
  256 frames; the trusted audio boundary converts them to stereo S16
  before AC'97 DMA. `ciel_pcm_wait()` blocks only the owner process until
  a chosen queue threshold is reached, with wakeups from the kernel loop.
  There is no audio capture or virtual audio-device filesystem node yet.
  The terminal handles simple commands itself and bridges its children's
  fd 0/1/2 to a bounded parent-owned byte stream and input queue. Full
  streams block child writers; the compositor wakes them when the terminal
  drains data. Child exit and window events wake only their owner. Programs
  without a terminal parent still write stdout to serial; pipes and a
  general pseudo-terminal device are not implemented.

### 1.6 Dependency direction today

```
apps/                  -> libui -> libgfx -> libciel + libc
system/coreutils/      -> libciel or raw syscalls
libciel                -> sdk/include/uapi/ciel
kernel/main.c          -> desktop + kernel loop
kernel/tty/            -> system/shell
desktop/ + system/shell -> kernel/fs/catalog.c -> ramfs and ELF header probes
desktop/               -> kernel graphics, filesystem, input and processes
```

The shell and desktop have separate source trees but still use private
kernel APIs. Running them as processes requires the interfaces in section 2.

### 1.7 Build and test

- GNU Make, host `gcc -m32`, host `ld`; NASM and `xorriso` for the ISO.
- Byte-reproducible kernel and ISO (`make verify-reproducible`).
- Host unit tests for the filesystem, shell, ELF loader and media decoders
  (`make test`). ASan and UBSan are enabled when available.
- `build/ciel.iso` contains the production kernel and user software.
  `build/ciel-test.iso` adds a separate kernel entry object and self-test
  (`tests/kernel/`), BIOS menu selection and `/tests` archive members.
  Both builds share the remaining objects.
- Headless QEMU scenarios with serial checks (`make check`, `tests/qemu/qemu_test.py`).
- Current memory acceptance in QEMU: 4 MiB boots the text console without
  the executable archive; 8 MiB starts the desktop with ring-3 menu
  programs (resolution selected from available RAM). With an unsupported display
  adapter, boot continues into the VGA text console.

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
| PC, 32-bit | i386 | MMU, paging | Existing, kept |
| PC, 64-bit | x86_64 | MMU, 4-level paging | Deferred |
| Nintendo DSi | ARM946E-S (ARMv5TE) + ARM7TDMI coprocessor | **MPU only, no MMU**, 16 MiB RAM | Planned |

The DSi has no MMU, so the kernel has two memory configurations:

- **MMU targets**: per-process page tables, higher-half kernel, as described
  in 2.4.
- **No-MMU targets**: one shared address space, position-independent or
  load-relocated executables, `spawn` instead of copy-on-write `fork`, fixed
  stack and heap sizes, MPU regions protecting the kernel from user code.

The DSi runs the full system (processes, shell, desktop), not a reduced
profile. Whether its process isolation uses the plain no-MMU model or a
software-emulated MMU is an open decision (TODO.md).

The desktop is the same on every target: the display driver reports the
mode (resolution, pixel format, screen count) and the desktop lays itself
out for it, from 1024x768 on a PC down to 256x192 on the DSi.

On the DSi the two screens have fixed roles. The top screen is the system
display. The bottom touch screen is an **input panel** owned by the
platform layer: an on-screen keyboard, switchable by an on-panel button to
a touchpad that moves the pointer on the top screen; the D-pad also moves
the pointer and the face buttons click. The panel emits the same key and
pointer events a PC keyboard and mouse produce, so the TTY, the desktop and
apps contain no DSi-specific input code.

```
 top screen (256x192)        console / desktop      <- display driver
 bottom screen (touch)       keyboard | touchpad    <- input panel
 D-pad, A/B/X/Y, L/R         pointer, clicks, mods  <- input panel
                                   |
                     key + pointer events (same as PS/2 on PC)
```

Code above the syscall boundary must not assume `fork`, file-backed `mmap`
or a fixed link address, so the same userspace builds for both. Platform
differences (PCI + ACPI on PC, a static device table and an ARM7 companion
processor on the DSi) stay inside `kernel/arch/<arch>/` and the per-arch
driver list.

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

- **Privilege and memory** (MMU targets; see 2.2 for no-MMU): unprivileged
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

- Expand `libraries/libc/` with stdio, allocation and a POSIX subset. Keep
  system calls in `libraries/libciel/` and process startup in `sdk/crt/`.
- Add PID 1 in `system/init/` to choose between a getty and the desktop.
- Run the existing `system/shell/` parser and execution engine in a process.
- Split external commands into `system/coreutils/` and `system/netutils/`.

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
kernel/
  arch/x86/           entry, linker script, CPU, paging, interrupts and SMP
  core/               boot services, logging, locks and timers
  drivers/            hardware by device class
  fs/                 VFS, ramfs, FAT, block storage and archive reader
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
  shell/              text shell, commands, parser and streams
  coreutils/          standalone cat and echo programs
desktop/
  compositor/         damaged regions, frame presentation, cursor and icons
  launcher/           application icon presentation
  session/            startup, frame pacing and shutdown
  shell/              input, wallpaper, overlays, menus and taskbar
  window_manager/     windows and process-owned surfaces
  include/            trusted desktop interfaces
apps/<dir>/           main.c and manifest for one installed bundle
libraries/
  libc/               freestanding string and memory functions
  libciel/            Ciel API and architecture-specific syscall wrappers
  libgfx/             tile drawing, font rendering and icon cache
  libui/              text-cell UI, widget layout, events and signals
  libimage/           shared BMP library and host-only image decoders
  libaudio/           shared WAV library and host-only audio decoders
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
