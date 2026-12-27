# Ciel

A small operating system for QEMU, written from scratch: its own 32-bit
kernel, VGA graphics driver, window manager, virtual filesystem and text
shell. It boots through its own BIOS El Torito loader and can start an
optional desktop with a taskbar and a start menu for ring-3 programs.

It is not based on Linux and contains no Linux userspace: the bootloader
uses BIOS services for disk and memory discovery, then enters the kernel,
whose code is from this repository (plus libgcc's arithmetic helpers).
Ciel also has a small, independently linked ELF32 userspace.

```
   +-----------------------------------------------------------+
   |  Ciel BIOS loader  -->  kernel/main.c  (text mode)        |
   |                              |                             |
   |            gdt -> idt/pic -> pit/rtc -> pmm/heap ->        |
   |            keyboard/mouse -> ramfs -> pci -> display       |
   |                              |                             |
   |                 desktop/session/session.c                  |
   |          window manager, taskbar, start menu, cursor       |
   |            /            |             |          \         |
   |      terminal      explorer        editor      sysinfo     |
   |            \            |             |          /         |
   |                     kernel/fs (one shared tree)            |
   +-----------------------------------------------------------+
```

## Quick start

```sh
sudo dnf install gcc binutils make nasm xorriso qemu-system-x86 \
                 libgcc.i686           # 32-bit libgcc for -m32 code
make                                    # builds build/ciel.iso
make run                                # boots it in QEMU
```

The first screen is the Ciel boot menu (3 seconds), then the text-mode boot log
for about three seconds, then the desktop.

Press Down once (twice on the test ISO) and Enter to keep the VGA console and run
the interactive shell. Type `desktop` to enter the graphical session. The
desktop compositor still runs in the kernel; there is no switch back to VGA.

From the VGA console or Terminal, try `which play`, `corebox ls /` or
`cat /system/docs/README.txt | head`. Each session runs its own copy of
the same ring-3 [shell](#shell). Commands run in the foreground unless
followed by `&`. Ctrl+C interrupts the foreground pipeline, not the shell.

At 8 MiB of QEMU RAM the graphical desktop can launch Terminal, File
Explorer, Text Editor, Image Viewer, Media Player, Calculator, System
Information, Control Panel and About as separate ring-3 ELF programs with their own
windows. Terminal owns a PTY master. The shell and its jobs use the other
end. Programs launched directly from the desktop write stdout to serial.
At 4 MiB Ciel boots into the text console with the same CD-backed commands.
Leave the CD attached: programs, libraries and assets are read throughout
the session. See [Live roots, build profiles and modules](docs/live.md).
Graphics also falls back to
the console on unsupported video hardware. This BIOS boot image is currently
for optical ISO media, not UEFI or a raw USB disk.

### Memory profiles

Use the same ISO for all machines. Try `make run MEM=4`, `make run MEM=8`,
`make run MEM=16` or `make run` (256 MiB). After device and filesystem
initialization, Ciel selects a profile from **free physical memory**, not the
installed total. The boot screen and serial log report the active limits.
`[WARN]` lists features skipped on low-memory boots.

| Free before graphics | Profile | Disk cache | Window rendering |
|---|---|---:|---|
| Below 8 MiB | Compact | 8 sectors | Smaller windows, no extra cached copy |
| 8 to under 24 MiB | Standard | 32 sectors | Larger windows and cached frames when space permits |
| 24 MiB or more | Expanded | 128 sectors | Same graphics, larger I/O budgets |

These are limits, not upfront allocations. The desktop selects the largest
supported boot mode that leaves at least 3 MiB for programs and kernel work.
With the default QEMU devices, 8 MiB boots at 800x600 and 16 MiB at 1024x768.
Storage access and write protections do not depend on the memory profile.

## Requirements

| Tool | Why | Fedora package |
|------|-----|----------------|
| `gcc` with `-m32` | compiles the freestanding 32-bit kernel | `gcc`, `libgcc.i686` |
| `ld` | links the kernel with a custom linker script | `binutils` |
| `nasm` | assembles the 16-bit BIOS loader | `nasm` |
| `xorriso` | writes the El Torito ISO | `xorriso` |
| `qemu-system-i386` | runs the image | `qemu-system-x86` |
| `python3` | build helpers and QEMU tests | `python3` |

Everything above is already present on a stock Fedora workstation except
possibly `libgcc.i686` and `nasm`.

## Build and run

| Command | Effect |
|---------|--------|
| `make` | build `build/ciel.elf` and `build/ciel.iso` |
| `make build/ciel-test.iso` | add the kernel self-test and a `/tests` tree with probes, SDK examples and fixture libraries |
| `make PROFILE=minimal run MEM=8` | run the smaller Live distribution (BMP and WAV providers only) |
| `make live-memory` | compare 8 MiB desktop boots with and without a 16 MiB resource |
| `make root-iso ROOT=UUID=...` | boot from CD but use an existing matching EXT2 system tree read-only |
| `make programs` | build ring-3 executables, libraries and manifests |
| `make run` | build and launch QEMU in a window (serial log to `build/ciel-serial.log`) |
| `make run-serial` | launch with the kernel log on your terminal |
| `make run-headless` | launch with no display (for the test driver) |
| `make runvnc` | launch QEMU with the display served over VNC |
| `make vncweb` | launch QEMU with password-protected VNC in a browser (`0.0.0.0:6080`, override `VNC_WEB_PORT`, `VNC_PASSWORD`, `VNC_WEB_HOST`) |
| `make usb-image` | create or reuse a sparse 4 GiB FAT32 USB development image |
| `make test` | build and run the host-side unit tests |
| `make check` | run host tests and the headless QEMU suite |
| `make storage-test` | check disposable FAT and EXT2 images, then run the 8 MiB storage scenarios |
| `make data-iso DATA_UUID=...` | build an ISO that selects one existing Ciel data image |
| `make installed-iso DATA_UUID=...` | require a password-protected Ciel profile, never a Live account |
| `make BOOT=fast BOOT_TIMEOUT=0` | omit normal progress and the BIOS countdown; Esc holds the menu if already pending |
| `make verify-reproducible` | compare two clean kernel and ISO builds |
| `make clean` | delete `build/` |
| `make resources` | assemble the bundled Crystal icon atlas |

Every target above builds for `ARCH=x86` (`make ARCH=x86 ...`), the only
target implemented today. The build picks its sources from
`kernel/arch/$(ARCH)/`, so a future port (e.g.
`ARCH=arm`) is a sibling directory tree, not a rewrite of this one; passing
an `ARCH` with no matching directory fails the build immediately with a
clear error instead of a wall of missing-symbol linker errors.

The desktop uses [Crystal SVG from KDE 3.5.10](third_party/crystalsvg/README.md)
by Everaldo.com Design Studio and the KDE Artists, alongside Ciel's swallow.
`resources/icons/` holds 66 icons at 16 and 32 px, with 48 px variants for
selected icons. The kernel links the ready-to-use `atlas.bin` directly:
256 little-endian ARGB colours followed by 256 x 512 one-byte indices.
`desktop/icons.h` maps names and sizes to rectangles. The individual BMPs
are full-colour copies; replacing one does not rebuild the atlas.

Drawing picks the exact size, centres a
slightly smaller variant, or box-filters a larger one down, and blends the
alpha edges. `widget_icon()` maps the legacy `icon_t` handles to names;
`widget_icon_name(x, y, size, "name")` draws any icon. Ring-3 programs do not
link a copy of the atlas: `ciel_canvas_icon()` fetches the pixels through
`CIEL_SYS_ICON` and keeps a 16 KiB per-process cache.

File Explorer opens the user's home directory. Right-click a document for
**Open with...** (Ctrl+O), then choose **Open once** or **Always use**.
To change or reset choices, open **Settings > Defaults** (Ctrl+D in Settings).
Try `open /system/docs/README.txt` from Terminal. See the
[matching and preference rules](docs/programs.md#documents-and-defaults).
Image Viewer decodes uncompressed 24/32-bit BMP and, with the optional
providers, PNG, JPEG and WebP in ring 3 (up to 320x192).
`/apps/image_viewer.app/assets/demo.bmp` is a sample.

Media Player decodes standard 16-bit mono/stereo PCM WAV in ring 3 and
submits bounded stereo frames through an audio handle. The ISO includes
`/apps/media_player.app/assets/demo.wav`. Both AC'97 and Intel HD Audio
support PCM playback in QEMU at 8 MiB. The player
lists up to 12 `.wav` and `.ogg` files beside the opened file, allows clicking tracks,
scrolling the playlist, previous/next, stop, Space to pause/resume, R to
restart, WAV timeline seeking and system volume changes. The optional
Ogg/Vorbis provider streams audio forward without seeking.

Other ring-3 applications can play raw PCM through
`libraries/libciel/include/ciel/api.h`:
`ciel_pcm_open()` accepts a fixed-width `ciel_pcm_format_t` with a sample
rate of 8-48 kHz, one or two channels, and 8 or 16 bits per sample.
Samples are interleaved unsigned U8 or signed little-endian S16. Call
`ciel_pcm_write(handle, buffer, frames)` with at most 256 frames per call;
it returns the number accepted and may return zero when the queue is full.
`ciel_pcm_wait(handle, maximum_queued_frames)` blocks only that process
until the queue reaches the threshold. Use `CIEL_AUDIO_DRAIN`, then wait
with a zero threshold before closing the handle. The kernel converts mono
and U8 input to stereo S16, owns the DMA buffer and releases the stream
if the process exits or faults. This API currently provides playback only,
not capture or a `/dev` audio node.

The exact QEMU invocation (also in `tools/run.sh`):

```sh
qemu-system-i386 -cdrom build/ciel.iso -m 256 -vga std \
                 -machine pc,pcspk-audiodev=ciel-audio \
                 -audiodev driver=pipewire,id=ciel-audio \
                 -device AC97,audiodev=ciel-audio \
                 -boot order=d -rtc base=localtime -name Ciel \
                 -netdev user,id=cielnet -device e1000,netdev=cielnet \
                 -drive file=build/ciel-usb.img,if=none,id=ciel-usb-disk,format=raw \
                 -device piix3-usb-uhci,id=ciel-usb \
                 -device usb-storage,id=ciel-storage,bus=ciel-usb.0,drive=ciel-usb-disk \
                 -serial file:build/ciel-serial.log
```

The run targets also attach `build/ciel-usb.img` through the emulated UHCI
controller. The image is sparse, formatted as FAT32 on first use, and reused
afterwards. Files placed in `build/usb-root/` are copied to its root:

```sh
mkdir -p build/usb-root
cp test-data.bin build/usb-root/
make run-serial
```

Override the image and source directory with `USB_IMAGE` and `USB_SOURCE`.

`-vga std` supports the default Bochs/QEMU **DISPI** mode switch. Press
**F2/F3/F4** during the three-second boot menu for BIOS VBE at 640x480,
800x600 or 1024x768 in 32-bit color. **F5/F6/F7** request the same sizes
in RGB565. If the BIOS does not offer that mode, Ciel tries normal startup.
See [display selection](docs/live.md#display-selection).

The default QEMU run uses an AC'97 device with the PipeWire audio backend, so
`beep` is audible through the host sound server. Set `AUDIODEV`,
for example to `driver=pa,id=ciel-audio` or `driver=none,id=ciel-audio`, when
another backend is required. Automated headless tests select `none` explicitly.
The `doremi` command starts a PCM playback test on a worker. The
current userspace Media Player handles PCM16 WAV and optional Ogg/Vorbis; the
former kernel-side player is not installed.

Use Up/Down and Enter in the BIOS menu. The normal image offers Desktop
and Text console. The test image inserts Kernel self-test between them;
it runs in-kernel checks and reports results on the serial port.

## Controls

### Desktop

| Key | Action |
|-----|--------|
| `Win` (tap), `Ctrl+Esc` or `F12` | open / close the start menu |
| `Up` `Down` | move through the focused categories or apps |
| `Enter` | expand / collapse a category, launch the selected app |
| `Right` / `Left` | focus the category's apps / return to the categories |
| `Esc` | close the start menu or a context menu |
| `Alt+Tab` | switch to the next window |
| `Alt+F4` | close the focused window |
| `Ctrl+Shift+Esc` | Task Manager |
| `Win+D`, `Ctrl+Alt+D` | show the desktop / restore the windows |
| `Win+E`, `Ctrl+Alt+F` | Files |
| `Win+T`, `Ctrl+Alt+T` | Terminal |
| `Win+I` | Settings |
| `Win+Left` / `Win+Right` | tile the focused window into a screen half |
| `Win+Up` / `Win+Down` | maximise / restore or minimise |

The start menu groups installed applications with a `[desktop]` entry by
category. `shortcut=1` also creates a desktop shortcut (double-click or
Enter opens it, right-click offers a menu). CLI-only bundles stay out of
the menu. Right-clicking the wallpaper or an empty part
of the taskbar opens a desktop menu; right-clicking a taskbar button offers
minimise/maximise/close, and a middle click closes it. Task Manager,
Settings, About and System Information are single instance: launching them
again raises the open window.

The taskbar tray shows the network state, the sound state (click mutes,
the wheel changes the volume), a memory gauge (click opens Task Manager) and
the clock (click opens a month calendar). Hovering any of them, a taskbar
button or a desktop icon shows a tooltip. Each window title bar and taskbar
button shows the icon of the program that owns it; double-clicking a title
bar maximises, and dragging a maximised window restores it.

Task Manager (`org.ciel.taskmgr`) samples once a second: a minute of
CPU and memory history, every process with its state, mapped user memory and
CPU share, and *End task* (or `Delete`) for any other process. It reads
`CIEL_SYS_PROCLIST`, `CIEL_SYS_LOADINFO` and ends tasks with
`CIEL_SYS_TERMINATE`; CPU load is measured from the ticks the kernel loop
spends halted. Applications use `int 0x80` to open a window,
submit bounded text-cell frames or tiled XRGB8888 surfaces, and block while
awaiting keyboard/mouse/resize events. Terminal supports basic ANSI cursor
movement, erase and color, selection by dragging, Ctrl+Shift+C to copy,
Ctrl+V or right click to paste and PageUp/PageDown or the mouse wheel to
scroll. It keeps 96 rows including the visible area. Installed manifests
export `edit`, `view` and `play`. Explorer browses directories,
previews unassociated files and opens files in the preferred text editor
with `E`. It creates, renames, copies, moves and removes
writable entries through bounded userspace calls. The arrows, Page Up/Down
and wheel cross 64-entry page boundaries; a `+` indicates another page.
The editor grows on demand to 256 KiB, with selection, clipboard, bounded
undo/redo and conditional save (`Ctrl+S`). Larger files open read-only;
Page Up/Down navigates 4 KiB chunks. Incomplete reads never enable saving.
These are new userspace implementations, not old
kernel-callback GUI apps.
`cat` demonstrates interactive input; Ctrl+D on an empty line ends it.
Full output queues block writers until Terminal drains them.
Calculator handles bounded integer arithmetic; System Information reads
system status through a validated syscall. Control Panel changes the
keyboard between US and ES through an `ioctl` on the console descriptor.
It also reads/configures network addresses, tests connectivity on request,
controls PCM volume/mute and switches wallpaper or supported display
modes. Configuration requests accept fixed-size values, not app callbacks.

`libraries/libui/include/ciel/widgets.h` provides a ring-3 UI toolkit:
column/row layouts, banners, panels, labels, editable fields, selectable
lists and buttons. Row layouts stack vertically when their minimum widths
do not fit. Widget actions and
signal subscriptions run entirely in the owning process; a changed signal
marks the view dirty, and `ciel_widget_flush()` paints it on demand.
Colors come from the compositor's semantic system palette; an application
can override its local palette without changing the system theme. A userspace
canvas painter and icons fetched from the shared kernel atlas
also let custom widgets keep the historical Ciel designs without running
application drawing callbacks in ring 0. Explorer, Calculator, Editor, About,
System Information, Control Panel, Image Viewer and Media Player now paint
their old-style views through this toolkit; Terminal keeps its dark,
text-cell console. The compositor validates window ownership, geometry, and
each copied 64x64-maximum pixel tile. A surface can reach 1024x768 (3 MiB)
so maximised and tiled windows fill the screen, but growth is refused when it
would leave the kernel less than 2 MiB; the old surface is then kept and
framed with the window colour. Apps open smaller windows at 8 MiB, and an
initial allocation failure retries at smaller window sizes. Existing text and BMP image APIs remain available. The
palette syscall negotiates its struct size so earlier 40-byte clients remain
safe. A shared clipboard copies at most 2048 bytes with a text/file
type, and the compositor coalesces timers and drag motion rather than
letting them crowd out keyboard input. This is not React or CSS:
live system-wide theme switching, general Unicode input, scalable fonts
and additional media formats still need work.

The mouse (if present - QEMU provides a PS/2 mouse by default) can click the
Start button and menu entries, focus windows, drag them by the title bar,
resize them by dragging the grip in the bottom-right corner, press the
minimise, maximise and close buttons in the title bar, and click taskbar
buttons to raise or minimise a window.

The `legacy-native-apps` tag preserves the older ring-0 applications
and their historical controls.

## Shell

The prompt starts at `sammy@ciel:~$` without a banner. Each console or
window owns its working directory, history (64 lines or 4096 bytes),
aliases and environment. Up/Down recall commands, Left/Right and Home/End
move the cursor, Tab completes unique local names, and Ctrl+L clears the
screen. `exit` or Ctrl+D at an empty prompt closes a window; VGA starts
a fresh shell. Closing a terminal ends its jobs.

### Commands

`help` lists commands; `help grep` shows usage. `corebox --help` lists
the local tools in `/system/bin/corebox.elf`. `ls /` and `corebox ls /`
run the same code. Network commands use `/system/bin/netutils.elf`.
The shell owns `cd`, `exit`, `history`, `source`, `export`, `unset`,
`alias`, job control, lookup, document launch and authorized system actions.
Built-ins cannot be pipeline stages or background jobs. To isolate a
session change use `shell -c 'cd /tmp; pwd'`.

| Command | Notes |
|---------|-------|
| `cd [dir\|-]` | no argument goes to the current user's home, `-` returns to the previous directory |
| `ls [-l] [-a] [-1] [path...]` | columns by default, `-l` adds size and modification time |
| `mkdir [-p] dir...` | |
| `touch file...` | creates or updates the timestamp |
| `echo [-n] text...` | |
| `cat [file...]` | with no argument it copies its input, which is what makes `... \| cat` work |
| `cp [-r] src... dst` | `-r` for directories, multiple sources need a directory target |
| `mv src... dst` | rename or move; refuses to move a directory into itself |
| `rm [-r] [-f] path...` | `-r` for directories, `-f` ignores missing files |
| `grep [-i] [-n] [-v] [-c] pattern [file...]` | regex search (`.`, `*`, `+`, `?`, `^`, `$`, `[classes]`), reads its input when no file is given |
| `pwd` | |
| `clear` | |
| `help [command]` | |
| `beep [frequency] [milliseconds]` | test the PC speaker (defaults to 880 Hz for 120 ms) |
| `doremi` | test PCM output with a short melody |

Extras: `tree`, `wc`, `head`, `tail`, `sort`, `stat`, `free`, `date`,
`uptime`, `uname -a`, `sysinfo`, `history`, `about`, `reboot`, `shutdown`,
`exit`, `mount` (list `/volumes`), `sync`, `umount` and `unmount`.
The `crash` diagnostic is available only on the test ISO.

### Operators

Stages run concurrently. Each pipe uses a 4 KiB ring regardless of input
size. The shell waits for all stages and reports the last stage's exit
status. Errors use descriptor 2, separate from the pipe.

| Syntax | Meaning |
|--------|---------|
| `cmd > file` | write the output to a file (created or truncated) |
| `cmd >> file` | append |
| `cmd < file` | read the input from a file |
| `cmd 2> file`, `cmd 2>> file` | redirect or append errors |
| `a \| b` | pipe a's output into b |
| `a & b`, `a ; b` | start a in the background, or wait for a before starting b |
| `a && b` | run b only if a succeeded |
| `a \|\| b` | run b only if a failed |

Words honour `'single'` and `"double"` quotes and `\` escapes, and a leading
`~` expands to the current user's directory (`/users/sammy` on Live).
`whoami`, `id` and `users` show the login name, current identity and
account list. `$USER`, `$HOME`, `$DISPLAY_NAME`, `$UID`, `$GROUP` and
`$GID` are initialized by Ciel. Changing these variables does not change
identity, permissions or the meaning of `~`. `$NAME` and `$?` expand outside
single quotes without reparsing or word splitting. `alias show=echo` defines
a single-word alias; `alias show=` removes it. `source FILE` runs one
line at a time in this shell; nested source is not supported. `shell -c`
does not print a prompt or accept background jobs.

Use `jobs` for group IDs, Ctrl+Z to suspend, `bg [id]` and `fg [id]`
to resume. Background terminal reads wait for foreground ownership.
`kill PID` targets a process in this session. Children are collected
automatically; `reap PID` handles an exited orphan.

There are eight process slots system-wide, including Terminal and the shell.
The interactive line limit is 511 bytes. External commands accept 16
arguments including the name, fitting in the initial stack page. `cat`,
`head` and `wc` stream input; `grep` accepts text lines up to 4096 bytes
and patterns up to 192 bytes. `tail` retains at most 16 KiB and `sort`
accepts up to 1024 lines in 16 KiB. Exceeding these limits reports an
error, not a truncated result. This is not a POSIX scripting language.

For example:

```sh
echo hello
cd ~/documents
echo hello > greeting.txt
cat greeting.txt
cat greeting.txt | grep hell
export WORD=hello
shell -c 'grep "$WORD" greeting.txt' && echo found
mkdir projects
cd projects
touch notes.txt
echo kernel test > notes.txt
cp notes.txt backup.txt
mv backup.txt archive.txt
ls
rm archive.txt
```

## Filesystem

The standard ISO uses a volatile RAM profile. An [explicit data image](#storage)
persists `/users`, `/config`, `/data` and managed additions to `/apps` without
changing application paths. `/run` and `/tmp` stay in RAM. `/shared`
persists on an authenticated profile and is visible to all its accounts.

| Location | Purpose |
|---|---|
| `/system` | Protected OS: `bin` utilities, `lib` official shared libraries, `docs` embedded help |
| `/apps` | Managed global `.app` directories, read-only after boot |
| `/config`, `/data` | Global settings and mutable state, including `apps/<id>` on demand |
| `/users/<name>` | Home (`~`) of the signed-in user: desktop, documents, downloads, pictures, music and videos |
| `~/.apps`, `~/.bin` | Personal bundles and independent command executables |
| `~/.config`, `~/.data`, `~/.cache` | Personal settings, data and regenerable cache, each with `apps/<id>` on demand |
| `/shared` | Shared files |
| `/volumes` | Read-only mounted filesystems; device names are not mount names |
| `/run`, `/tmp` | Runtime state and scratch files respectively |

There are no placeholder device or process filesystems. Devices remain
kernel objects. The boot image carries no initrd. If the system cannot
mount, the monitor provides only `mem`, `retry`, `reboot` and `shutdown`.

### Applications and commands

A bundle is a directory such as `/apps/editor.app/` with a text `manifest`
and `main.elf`. The permanent ID (`org.ciel.editor`) is independent of both
the physical folder and the visible name. Only add `bin/`, `lib/`,
`assets/` or `locales/` when used. Files shows an installed bundle as one
entry with its manifest icon and name. Double-click launches its graphical
entry; Ctrl+Enter opens the folder. Ctrl+H toggles hidden files.

Global bundles come from the OS image. To install a personal bundle,
copy it into `~/.apps` and run `refresh`. Do the same after removal or
changes. Personal software cannot claim an official `org.ciel.*` identity
or override an installed global ID. This is not a user authentication system.

The shell checks built-ins first. Use a slash for an explicit path
(`./tool`, `../program.elf` or `/volumes/Storage/tool.elf`). Bare external
names search protected `/system/bin`, then `~/.bin`, then personal and
global `[commands]` exports, in that order. For competing exports within
one scope the smallest ID in lexical order wins. File lookup tries the
exact name and then `.elf`. `which` reports the result; `run` bypasses
built-ins. The current directory is **not** implicitly on the search path.

See [Building Ciel programs](docs/programs.md) for INI syntax, installation,
private libraries, resources, and the libciel API. A running bundle cannot be modified,
renamed or removed until its last process exits.

### Storage

Ciel currently supports several block transports. ATA PIO is the simplest
legacy path and uses polling with 28-bit LBA over 512-byte sectors. AHCI
supports SATA disks and ATAPI Live CDs, including QEMU's Q35 machine.
VirtIO-blk is available for virtual machines. UHCI, EHCI and xHCI support
one USB mass-storage device via BOT/SCSI. All of them feed the same partition and
filesystem layers and mount supported volumes below `/volumes/`.

**Accounts and persistent storage.** With `mkfs.ext2` installed, create a **new**
image once. Keep it outside `build/` so `make clean` cannot erase it. The
helper refuses an existing path and prints the filesystem UUID. Keep that UUID
for future ISO builds.

```sh
data_uuid=$(python3 tools/create_data.py "$HOME/ciel-data.img" \
    --user "alice:admins:Alice Example" --user "bob:users:Bob Example") &&
make -j16 installed-iso DATA_UUID="$data_uuid"
qemu-system-i386 -m 8 -vga std -boot d -cdrom build/ciel-installed.iso \
    -drive file="$HOME/ciel-data.img",format=raw,if=ide,index=0
```

Use `--user NAME[:GROUP[:DISPLAY]]` once per account, up to 32. The
default group is `users`; `admins` may also write `/config` and `/data`.
All programs started by an administrator inherit those rights. Use a
regular account for daily work. `--disable NAME` reserves a disabled
account without a usable password. Names start with a lowercase letter
and contain up to 31 lowercase letters, digits, hyphens or underscores.
Display names use up to 47 printable ASCII characters. Passwords are
prompted twice on a private terminal, never passed on the command line.
Use 15-127 printable ASCII characters; boot login uses the US keyboard.

This is offline provisioning, **not** a standalone hard-disk installer.
The ISO still boots the PC. Login protects access through Ciel, not against
someone reading or changing the disk offline. There is no disk encryption,
secure boot, in-session account switching or online password change yet.
Reboot using the same ISO and disk. To update Ciel, rebuild `installed-iso` with
the **same** UUID; do not rerun the creation helper. `blkid -s UUID -o value`
can recover the UUID from the offline image. Factory bundles come from the
ISO, while additional global bundles live on the disk and personal installs
go in `~/.apps`. A factory bundle wins a directory-name collision without
overwriting the disk copy. Neither global source is writable by ordinary apps.

Only a unique, clean EXT2 match with the Ciel marker, profile layout and
write/flush support is activated. Failure stops profile startup; there is no
silent fallback to `sammy`. Without an explicit profile the Live ISO still
auto-starts in RAM. For a disposable **unauthenticated** development
profile, use `tools/create_data.py IMAGE --live` with `make data-iso`.
This legacy mode is not appropriate for private data. Ciel
never formats a detected disk. Use only trusted profile images: UUIDs are
selectors, not proof of origin. `sync` flushes writes; shut down from Ciel
before checking the detached image with `e2fsck -fn`. There is no journal,
automatic repair or power-loss atomicity.

Direct volumes and MBR, extended MBR and GPT partitions can expose FAT16,
FAT32 and EXT2. External mounts default to read-only. Files lists them under
`/volumes` using a label, GPT name or `Storage`, with suffixes for duplicates.
Mount names are not permanent identities. In the text console, use
`unmount /volumes/Backup` after closing files. See the
[storage contract and limits](ARCHITECTURE.md#storage-contract).

## Architecture

| Area | Files | What it does |
|------|-------|--------------|
| Boot | `boot/bios/`, `boot/common/`, `kernel/arch/x86/{boot.S,linker.ld}` | El Torito BIOS loader, shared boot information, protected-mode entry; kernel linked at 1 MiB |
| Arch | `kernel/arch/x86/` | GDT, IDT + 48 interrupt stubs, 8259A PIC, PIT, CMOS RTC, CPUID, reboot/power-off, page tables - everything specific to the target picked by `make ARCH=...` (only `x86` exists today) |
| SMP | `kernel/arch/x86/{acpi,lapic,smp,trampoline.S}` | ACPI MADT parsing, local APIC, AP bring-up (see below) |
| Memory | `kernel/mm/`, `kernel/arch/x86/{pmm,paging}.c` | bitmap page frame allocator over the boot information memory map and the x86 page tables (arch-specific, under `kernel/arch/x86/`); first-fit heap with coalescing that grows by taking new arenas from the frame allocator (portable, under `kernel/mm/`) |
| Devices | `kernel/drivers/<class>/` | drivers grouped by device class (`bus`, `block`, `net`, `usb`, `input`, `video`, `audio`, `char`): COM1 serial log, VGA text console, PCI enumeration, Bochs DISPI mode setting, PS/2 keyboard, PS/2 mouse with IntelliMouse wheel support |
| Graphics | `kernel/gfx/` | double-buffered framebuffer with multi-region dirty upload, rectangles, lines, gradients, alpha blending, clipping stack, 8x16 bitmap font |
| Filesystem | `kernel/fs/` | node tree, path resolution, textual path helpers |
| Shell | `system/shell/` | byte streams, tokeniser/parser, execution engine, built-ins and catalog lookup |
| Networking | `kernel/net/` | Ethernet, ARP, IPv4, ICMP, UDP, DHCP, DNS, TCP/HTTP and async jobs |
| Libraries | `libraries/libc/`, `libraries/libciel/` | Freestanding C routines and Ciel syscall wrappers |
| Graphics libraries | `libraries/libgfx/`, `libraries/libui/` | Tile drawing, icons, text UI and widgets for ring 3 |
| Media libraries | `libraries/libimage/`, `libraries/libaudio/`, `libraries/media/` | Ring-3 providers and discovery |
| Desktop | `desktop/` | Window manager, decorations, launcher, taskbar, menus and event loop |
| Applications | `apps/<dir>/` | Source and INI manifest for each bundle |
| SDK | `sdk/` | Shared ABI, startup code, linker scripts and examples |

User programs include headers from `sdk/include/uapi/` and the libraries'
`include/` trees. Only the desktop compositor still uses private kernel
interfaces. See [Building Ciel programs](docs/programs.md) for examples.

### Decisions worth knowing

**i386, protected mode, separate user mappings.** The kernel uses
supervisor-only 4 MiB identity-mapped pages (`CR4.PSE`); its physical and
virtual addresses are equal. A `run` process gets its own page directory,
with 4 KiB user pages at `0x40000000` for its ELF and a separate stack. It
cannot access the kernel or another process's pages. Kernel-linked apps
still share the kernel address space with no isolation.

**Default display path.** The BIOS loader leaves the
machine in VGA text mode, and the kernel switches to graphics on its own by
programming the DISPI registers (ports 0x1CE/0x1CF) and reading the
framebuffer address out of BAR0 of the PCI display device, rather than
hardcoding QEMU's 0xFD000000 or dropping to real mode for a BIOS call.

**Damage-based compositing.** Drawing goes into a system-memory back buffer;
`gfx_present()` copies only the changed regions to the adapter. When memory
permits, windows keep a cached copy of the last rendered frame for fast moves.
Compact mode repaints directly from the client contents. Closing or minimising
one repaints only
the rectangle it uncovered (the wallpaper there, plus any window now exposed
by it), not the whole desktop. A full repaint is reserved for opening a
window or a z-order change (focus, Alt-Tab), where recomputing what is
visible everywhere is simplest. The mouse cursor is painted on top of the
finished frame and lifted off again, so moving the mouse uploads a small region
rather than three megabytes.

**Descriptors, not buffered pipeline stages.** The shell uses the same
[spawn and descriptor API](docs/programs.md#descriptors-and-sessions) as
any other program. The kernel owns queues and terminal line discipline.

**The desktop compositor remains a kernel service.** A kernel-owned loop
advances workers and preemptible ring-3 programs before calling an optional
TTY or desktop tick. A CPU-bound userspace program cannot monopolize the
console, and a keyboard read parks only its caller. Kernel UI callbacks
can still block the loop if they never return; per-CPU run
queues and userspace services remain future work.

**Asynchronous workers and kernel threads.** `kernel/core/async.c` provides a
stackless state-machine API for short operations, while `kernel/sched/thread.c`
and `kernel/arch/x86/context.S` provide real kernel threads with private
stacks. Async tasks and threads are both run outside interrupt handlers, and
the kernel loop gives each subsystem a bounded scheduling budget. Threads can
call `thread_yield()`, `thread_sleep()` and `thread_exit()`; networking can
therefore use a blocking-looking worker API without blocking the GUI. The PIT
can preempt a running worker, while explicit yields and blocking calls
remain available for predictable hand-off points.

`kernel/sched/sync.c` supplies scheduler-aware mutexes and auto-reset events.
`kmutex_lock()` and `kevent_wait()` put the current worker in a blocked state
instead of spinning; an unlock or signal wakes it. Interrupt handlers should
only publish data and wake a worker, never acquire a mutex or execute a
blocking operation.

**FPU and SSE.** Kernel code uses `-mgeneral-regs-only -mno-sse -mno-sse2`.
The kernel, bundled programs and SDK default to `-march=i586`. The minimum
is a Pentium-class CPU with CPUID, x87 and PSE (4 MiB pages), not a 386
or 486. SSE2 is optional. The scheduler uses FNSAVE/FRSTOR on x87-only
systems or FXSAVE/FXRSTOR with FXSR and SSE. A ring-3 process acquires
private state on its first floating-point or SSE instruction. Third-party
programs may still require newer CPU instructions.

**SMP: real cores, sharing the thread pool.** `kernel/arch/x86/acpi.c` reads
the RSDP found by the BIOS loader and walks RSDT/XSDT to
the MADT to find every CPU's APIC ID and the local APIC's address;
`lapic.c` then sends each one the INIT-SIPI-SIPI sequence. Every
application processor boots through `trampoline.S` - 16-bit real mode code
linked at a fixed low
physical address so its SIPI vector is known at build time - which loads
the boot processor's own flat GDT, enters 32-bit protected mode, and calls
into `smp.c:ap_entry()`, which activates the shared identity-mapped page
directory, enables its own FPU/SSE, loads the shared IDT, brings up its
own local APIC, and then runs `thread_run()` in a loop forever, pulling
work from the same `threads[]` pool the boot processor's kernel loop
does. `kernel/core/spinlock.c` gives the scheduler (and the heap and the
physical frame allocator, both former `irq_save()`-only critical sections
that a second core running concurrently would have raced) real cross-core
locks - `irq_save()`/`irq_restore()` alone only ever stopped the *calling*
core's own interrupts.

Not everything is safe to hand to another core yet, since the filesystem
tree and the network stack still have no locking beyond `irq_save()`.
`thread_spawn_pinned()` keeps workers that touch these systems on the boot
processor. Self-contained kernel work can use `thread_spawn()` on any core.
Image Viewer and Media Player decode their files in their own processes.

Getting here surfaced a real, pre-existing bug: `thread_run()` published
`current` before setting `scheduler_switching`, leaving a window where a
timer tick could preempt a thread before its stack switch had actually
happened, capturing an interrupt frame that pointed at the *scheduler's*
stack instead of the thread's own. It was latent on a single core (nothing
ran long enough between yields to hit the window) and became reachable
once a genuinely long-running, non-yielding thread - image decode - gave
the timer something to land on mid-instruction.

**Devices and drivers.** PCI enumeration publishes immutable bus records into
the small driver model (`kernel/core/driver.c`). Built-ins register through
[phased linker records](ARCHITECTURE.md#13-kernel-subsystems); verified modules
register at runtime. Each device binds to at most one matching driver.
Storage drivers publish disks without mounting them.
PCI helpers expose command/status, IRQ routing, BARs and bus-master
enablement. `kernel/mm/dma.c` exposes physically contiguous DMA buffers behind
an API that can later absorb virtual-to-physical mappings. The Ethernet stack
prefers e1000, then tries Realtek. RTL8139 runs in QEMU; RTL8168/8169 are
experimental, with descriptor tests only. Networking is a small
polling-oriented kernel service rather than a userspace socket subsystem.

**Application isolation.** The build packages the ELF programs, manifests,
shared libraries and sample media listed in the build rules. The kernel
projects the selected volume's `/system` and `/apps` into the RAM namespace.
Both the desktop and the text shell use the same launch path in `kernel/proc/`:
`activation.c` selects an instance, `spawn.c` loads the ELF into a private
address space and `execution.c` enters ring 3. The old fixed-slot loader and its ABI are archived
under the `legacy-native-apps` tag.

The current GUI extension uses process-scoped integer
window handles, copied text cells and blocking event delivery. Apps can
also submit a bounded RGBA image or update a bounded XRGB window surface
through copied pixel tiles; no pointer to app code enters the compositor.
Filesystem calls use live descriptors and 64-bit sizes and offsets.
`ciel_rename()` and `ciel_copy()` reject an existing target. Copy streams
data in 1 KiB chunks and bounds recursive descent to 16 levels. Rename
cannot cross mounts. The global settings `ioctl`s validate scalar values
and copied structures but do not provide user accounts or per-app
permissions yet.

**Shared libraries.** The ELF32 loader follows bounded `DT_NEEDED` chains
and resolves `R_386_RELATIVE`, `R_386_32`, `R_386_GLOB_DAT` and
`R_386_JUMP_SLOT` relocations in writable library pages before starting
a process. It accepts SysV `DT_HASH` and bounded GNU `DT_GNU_HASH` symbol
tables, including libraries and executables linked with GNU hash alone.
Library code can call into another `.so` and use its own private
mutable state.
Image Viewer and Media Player use `libimage.so.1` and `libaudio.so.1`
to discover decoders. Programs can also call `ciel_dlopen()` and
`ciel_dlsym()`. Reserved OS names resolve only in `/system/lib`; other names
search the bundle's `lib/` first, then `/system/lib`. Up to 32
shared objects receive page-aligned regions sized to their ELF load
segments inside the 4 MiB i386 user address space. There is no 64 KiB
per-library limit; the shared objects together must fit between the
executable and user stack/TLS. The kernel caches their read-only pages
once, maps those physical frames into each process as read-only, and
allocates writable data pages privately. Cache entries identify a backing
file, so different installations can use the same library basename.
QEMU tests cover loading a library larger than 64 KiB at 8 MiB,
private state across processes, dependency resolution, rejection of
malformed relocation targets and missing dependencies, invalid GNU hash
tables, and a ring-3 write to shared code.
`DT_INIT` and
`DT_INIT_ARRAY` constructors run in dependency order through the Ciel
userspace startup or `ciel_dlopen()` wrapper, never inside the kernel.
`ciel_dlclose()` releases a process's private library pages when neither
an open handle nor a dependency needs them; reopening the library creates
fresh writable state and runs its constructors again. Outstanding function
pointers must not be called after the final close. Unused immutable
code can be reused or evicted. `DT_FINI` and `DT_FINI_ARRAY` destructors
run in reverse dependency order in ring 3 on a clean return from `main`,
`ciel_exit()` or `ciel_dlclose()`. A kill or fault releases resources
without running untrusted cleanup code.
ELF32 i386 TLS in a shared object has a private, bounded process block
addressed through `%gs`. The loader supports initial-exec
`R_386_TLS_TPOFF`, global-dynamic `R_386_TLS_DTPMOD32` and
`R_386_TLS_DTPOFF32`, including imports from another `.so`. The freestanding
`libcielrt.so` supplies `___tls_get_addr` in ring 3. `dlsym` on exported
TLS variables returns a process-local pointer; reopening a library resets
its TLS template without moving other loaded modules.
Bounded `DT_VERSYM`, `DT_VERDEF` and `DT_VERNEED` metadata select the
required library version for ELF relocations; `ciel_dlvsym()` selects an
explicit version, while `ciel_dlsym()` chooses the default export.
Malformed tables and unavailable versions fail the load.

This is an initial ELF dynamic-linking subset, not a Linux/glibc loader:
shared libraries can import symbols from supported `.so` dependencies, but
not from the executable or host libc. TLS is bounded to one user thread
per process and a single page for all modules. Multiple user threads,
weak-version fallbacks, text relocations and lazy binding remain
unsupported; their ELF
requirements are rejected instead of running them incorrectly. Executables
still use a fixed load address and Ciel startup code; disk-backed libraries
leave the cache on last use. `PT_INTERP`, Linux syscalls, glibc's thread,
signal, memory-mapping and file-descriptor contracts are not implemented:
these features make ELF linking more capable, but do not make unmodified
glibc binaries runnable on Ciel.

## Error handling

Kernel CPU exceptions are fatal and reported: the handler paints a panic screen
with the exception name, error code, faulting `EIP`, `CR2` and a full
register dump, writes the same text to the serial port, and halts. The panic
path also works before the graphics stack is up (it falls back to the VGA
text console) and refuses to recurse. User-originated exceptions instead
terminate only the affected process.

The test ISO alone exposes these diagnostics:

```sh
crash divide   # division by zero      (exception 0)
crash opcode   # invalid instruction   (exception 6)
crash gpf      # bad segment selector  (exception 13)
crash panic    # an explicit kernel panic
```

Ordinary mistakes are *not* fatal: invalid paths, missing arguments, bad
options, unterminated quotes, deleting a non-empty directory, moving a
directory into itself and so on all produce an error message and a non-zero
exit status.

## Testing

Run `make test` for fast host checks of the filesystem, shell parser, regex, media
decoders and ELF loader. The build enables ASan and UBSan when available.

`make check` also verifies the packaged image and runs QEMU scenarios
sequentially on QMP port 4455. They cover BIOS self-test, 4 MiB text boot,
display fallback, process isolation, preemption, child ownership, PCM
(including WAV capture from Intel HDA), RTL8139 DHCP,
shared objects and recovery after loader errors. The session test runs the
same commands on VGA and a PTY, streams a 10 MiB disposable log with 8 MiB
RAM and checks job isolation, slot exhaustion, hangup and recovery.

Run `make storage-test` separately, not alongside `make check`. It needs
dosfstools, mtools and e2fsprogs. It tests partition maps, Unicode VFAT
names, full volumes, sparse files above 4 GiB and independent offline
checks. It runs the production launcher with a temporary USB disk, reads it
from Terminal, disconnects it and checks that the desktop still responds.
QEMU also reads 12 MiB with 8 MiB RAM, then boots a profile via ATA,
installs personal bundles, writes via AHCI and reopens the same profile
via VirtIO. USB tests use direct root ports and also disable PS/2 to
verify the USB keyboard and relative mouse on all three host controllers.

For desktop changes, run the 8 MiB integration test directly.

```sh
make -j16
python3 tests/qemu/qemu_test.py --iso build/ciel.iso --mem 8
```

The production scenario opens Terminal by keyboard and starts WAV playback.
`make check` also uses `build/ciel-test.iso` with `--probes` for GUI handle
and surface isolation and a large child write. Tests observe process exits
and device events on the serial port. Use `make run` to inspect layout,
pointer interaction and rendering.

## Known limitations

* Resizing only grows or shrinks from the bottom-right corner; toolbar
  buttons in a very narrow Explorer window still clip.
* The font covers ASCII, a few hand-drawn UI symbols, and the Latin-1
  Supplement (0xA0-0xFF: accented Western European letters). No Unicode
  beyond that, and there is no keyboard layout that can type those bytes -
  they only render if a file already contains them.
* Persistence requires a selected EXT2 image. The FAT writer is available to
  explicit kernel mounts, not an automatic write policy for removable media.
* There are no user accounts, per-app settings permissions, userspace
  signals, per-CPU run queues, NTFS, USB hubs or USB hotplug enumeration.
  Attach USB devices before boot. Keyboards and mice must implement HID
  boot protocol; see [PC device coverage](docs/live.md#pc-device-coverage).
  The ring-3 ABI includes writable session files, window surfaces, audio,
  dynamic libraries and bounded settings requests; it does not yet provide
  POSIX compatibility. Up to eight processes share the boot processor
  while its kernel-owned loop runs.
* The RTC is read directly, so the taskbar clock follows the host clock via
  `-rtc base=localtime`; without that flag QEMU reports UTC.
* Graphics requires Bochs DISPI or the optional BIOS VBE mode. Without
  either, Ciel keeps the text console. Physical PC support is unverified;
  boot still needs a BIOS and a supported controller for the system medium.

## What is original and what is reused

Written for this project: the kernel and all of its subsystems (boot code,
descriptor tables, interrupt handling, timer/RTC, memory management, PCI
scan, VGA/DISPI driver, graphics engine, keyboard and mouse drivers,
filesystem, shell and parser, window manager, widgets and userspace
programs), the build system, the test harnesses and this documentation.

Reused: `libgcc` for 64-bit division helpers; the glyph shapes in
`resources/font8x16.c`, which `tools/mkfont.py` rasterised once from
Liberation Mono on the host - the font *renderer* is ours, only the bitmaps
are derived. No operating system code was copied from another project.

## Repository layout

[Architecture](ARCHITECTURE.md#3-repository-layout) maps each source
directory to its responsibilities and describes the remaining work to
run the desktop as a process. [Building Ciel programs](docs/programs.md)
covers adding an application, linking libraries and testing in QEMU.
