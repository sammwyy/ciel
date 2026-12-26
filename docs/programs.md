# Building Ciel programs

Run Make from the repository root. `make -j16 programs` builds the ring-3
targets. `make -j16` also builds the kernel, sample media, initrd and ISO.
The bootloader can omit the initrd on low-memory machines, so documents
under `rootfs/` are embedded separately and remain available in text mode.

The default build also writes `build/compile_commands.json`. The repository
configures clangd to read it, so kernel and userspace files see their own
headers even when they share names such as `<ciel/desktop.h>`.

## Source and installed paths

| Source | Build output | Path inside Ciel |
|---|---|---|
| `apps/editor/main.c` | `build/ramfs/apps/editor.app/main.elf` | `/apps/editor.app/main.elf` |
| `apps/editor/manifest` | `build/ramfs/apps/editor.app/manifest` | `/apps/editor.app/manifest` |
| `system/coreutils/cat.c` | `build/ramfs/system/bin/cat.elf` | `/system/bin/cat.elf` |
| `libraries/libimage/bmp.c` | `build/ramfs/system/lib/libcielbmp.so` | `/system/lib/libcielbmp.so` |
| `sdk/examples/hello.c` | `build/ramfs/tests/hello.elf` | `/tests/hello.elf` (test only) |

`make` and `make run` use `build/ciel.iso`. `make build/ciel-test.iso` adds
the kernel self-test and `/tests` (probes, SDK examples and fixture libraries).
Both archives use explicit member lists, never a recursive copy of staging.

## Bundle layout and installation

A `.app` is a real directory. A simple application needs only `manifest`
and `main.elf`. Additional executables can go in `bin/`, private libraries
in `lib/`, original resources in `assets/` and translations in `locales/`.
There is no required main executable when all entries point elsewhere.

For the global image, create `apps/<dir>/main.c` and `apps/<dir>/manifest`.
[The build](../sdk/programs.mk) discovers manifests and stages both files
in `/apps/<dir>.app`. Start with [About](../apps/about/main.c) for widgets
or [Terminal](../apps/terminal/main.c) for text cells. For additional files,
add build rules for their paths under `$(STAGE)/apps/<dir>.app/` and include
the outputs in `RAMFS_FILES`, as for the media samples. Installing globally
requires building the ISO or provisioning a distinct bundle under `apps/`
on the offline data image. Ordinary clients cannot write `/apps`.

For a personal install, copy the complete directory into `~/.apps/` in
Ciel, then run `refresh` in either shell or call `ciel_app_refresh()`.
Repeat after a change or removal. Close running instances before changing
their bundle. Files shows hidden entries with Ctrl+H; Ctrl+Enter inspects
a bundle. Personal installs persist with a [selected EXT2 profile](../README.md#storage);
the standard ISO keeps them in RAM for this session.

## Manifest

Example `notes.app/manifest` with a graphical entry and two names for a tool:

```ini
[app]
id=org.example.notes
name=Notes
version=1.0.0
summary=Write a short note

[desktop]
exec=main.elf
category=Accessories
icon=system:editor
shortcut=1

[commands]
notes=main.elf
format-notes=bin/format.elf
fmt-notes=bin/format.elf
```

Use exact `key=value` lines (LF or CRLF, at most 4096 bytes per manifest).
Blank lines and lines starting with `;` or `#` are ignored. Sections and
keys cannot repeat. Unknown keys, malformed entries and missing targets
exclude the whole bundle.

- `[app]` requires `id`, `name` and `version`; `summary` is optional. Use a
  lowercase dotted ID, independent of the visible name and directory. Each
  component starts with an ASCII letter or digit and also permits `-` and `_`.
  `org.ciel.*` is reserved for global software. A global ID takes precedence
  over the same personal ID; duplicate IDs in one scope are excluded.
- `[desktop]` requires `exec`. Without it the bundle has no graphical entry.
  `category` defaults to Programs; `shortcut=1` requests a desktop icon.
  Use `system:<name>` from [the atlas](../desktop/icons.h) or a relative
  path to a square, uncompressed, bottom-up 24/32-bit BMP up to 64x64.
- `[commands]` maps names to executables. Names are case-sensitive, start
  with a letter or digit and may include `-`, `_`, `+` and dotted components.
  Every bundle must have a desktop entry, commands, or both.
- Internal paths are relative, with no empty, `.` or `..` components,
  backslashes or colons. Declared executables must be `.elf` files with
  supported ELF32 headers. The full loader checks segments at execution.

## Resolution and process context

Both shells check their own built-ins first. A slash selects an explicit
absolute or relative path, e.g. `./tool`, `../bin/tool.elf` or
`/volumes/Storage/tool.elf`. Otherwise look in this order:

1. `/system/bin` (protected utilities).
2. `~/.bin` (standalone personal executables).
3. Personal command exports.
4. Global command exports.

File lookup tries the exact name and then `.elf`. A tie between exports
in one scope goes to the lexicographically smallest ID. No implicit current
directory search or per-app PATH entries. Use `which NAME` for the shell's
answer; `run NAME` bypasses built-ins. A standalone executable needs no
manifest. `cd` changes the working directory inherited by child processes.

Use `<ciel/api.h>` with the constants in [apps.h](../sdk/include/uapi/ciel/apps.h).
Paths hold up to 511 bytes plus NUL, individual names 63 plus NUL. Path
queries return zero on success and fail rather than truncate.

```c
char path[CIEL_PATH_MAX];
if (ciel_path(CIEL_APP_BUNDLE, "assets/start.txt", path, sizeof(path)) == 0) {
    int fd = ciel_open(path);
    if (fd >= 0)
        ciel_close(fd);
}
```

- `ciel_path(kind, NULL, out, capacity)` returns a known directory, e.g.
  `CIEL_PATH_HOME`, `CIEL_PATH_DOCUMENTS`, `CIEL_PATH_DOWNLOADS`,
  `CIEL_PATH_TEMP` or `CIEL_PATH_VOLUMES`. Pass a relative member instead
  of `NULL` to append it. `CIEL_PATH_CWD` accepts ordinary paths including
  `..` and absolute paths. `ciel_chdir` changes the process directory.
- `CIEL_APP_ID` and `CIEL_APP_BUNDLE` come from the resolved executable,
  never `argv[0]`. They are unavailable outside registered bundles.
- `CIEL_APP_CONFIG`, `CIEL_APP_DATA` and `CIEL_APP_CACHE` create the
  directory `apps/<id>` under `~/.config`, `~/.data` and `~/.cache`
  respectively. `CIEL_APP_GLOBAL_CONFIG` and `CIEL_APP_GLOBAL_DATA` do
  the same under `/config` and `/data`. The optional member is not created.
  The ID keeps state independent of installation location; these paths
  are conventions, not access-control boundaries.
- `ciel_app_info(id_or_absolute_bundle, &info)` returns metadata including
  installation scope, GUI availability and an icon key for `ciel_canvas_icon`.
  `ciel_app_launch(id, optional_argument)` starts the graphical entry.
- `ciel_command_resolve(name, out, capacity)` queries external commands.
  `ciel_spawn(name_or_path, argc, argv)` resolves and starts one; both
  launch calls return a PID or `-1`. Use `ciel_wait` to collect a child.

## Adapting to available memory

Use `ciel_widget_roomy()` before opening a window to choose between a
compact and a larger layout. The hint considers the boot profile, current
memory headroom and display width. It is not a reservation: handle failed
allocations and resize events even when the hint returns true. Do not
duplicate RAM thresholds in individual applications.

## Files and directories

`ciel_open` opens for reading. Use `ciel_open_flags` with `CIEL_O_WRONLY`
or `CIEL_O_RDWR` and optional `CIEL_O_CREAT`, `CIEL_O_TRUNC` or
`CIEL_O_APPEND` for writes. Independent opens have independent offsets;
append selects the current end on every write. Close with `ciel_close`,
including after errors. Exit releases outstanding descriptors.

- `ciel_read` and `ciel_write` return a byte count or a negative error.
  Loop on short transfers; regular files currently transfer at most 1024
  bytes per syscall. A zero read on a nonempty request means EOF.
- `ciel_seek(fd, uint64_t absolute)` returns the new `int64_t` position
  or `-1`. On i386 the offset enters in EDX:ECX and returns in EDX:EAX.
  `ciel_stat` and `ciel_readdir` use a 64-bit `ciel_dirent_t.size`.
- `ciel_opendir(path)` opens a directory descriptor. `ciel_readdir(fd, &entry)`
  returns 1 for an entry, 0 at the end, negative on error. Close it like a
  file. Reopen to refresh after directory changes; iteration is not a snapshot.
- Rename retains file identity. Unlinking an open RAM file removes its name
  but leaves its contents accessible through the old descriptor. Mounted
  filesystems reject removing an open object; close first. For a cross-mount
  move, copy, verify the destination and only then remove the source.
- `ciel_sync()` requests a global flush. Check its result; `ciel_close` is
  not a durability barrier. A successful sync does not make RAM persistent.

## Link libraries

The SDK exposes the shared ABI under `sdk/include/uapi/ciel/`. Most
programs define `main` and use the wrappers declared in `<ciel/api.h>`.
The startup object in `sdk/crt/` runs constructors, calls `main`, runs
destructors and exits. The low-level hello example supplies its own
`_start` and calls the ABI directly.

The build links `libciel.a` and `libc.a` for programs using the startup
object. GUI programs also link `libui.a` and `libgfx.a`. Only referenced
archive members are pulled in. Use `<ciel/widgets.h>` for controls,
`<ciel/canvas.h>` for tile drawing and `<ciel/ui.h>` for text cells.
Fetch icons through `ciel_canvas_icon` so the kernel keeps the only atlas.

Shared libraries are declared in [libraries/libraries.mk](../libraries/libraries.mk).
Declare the required shared object as a prerequisite of its executable
in `sdk/programs.mk`, as Image Viewer does for `libcielbmp.so`. The
linker records the library's SONAME. `DT_NEEDED` and `ciel_dlopen` accept
library basenames, not paths. `libc.so`, `libciel.so`, `libcielbmp.so` and
`libcielwav.so` resolve only from `/system/lib`. Other dependencies search
the owning bundle's `lib/` first and then `/system/lib`, never the working
directory. Two bundles can supply different files with the same SONAME.
Only test executables directly under `/tests` use `/tests/lib`.

## Test a change

```sh
make -j16
make test
python3 tests/qemu/isolation_image_test.py
python3 tests/qemu/qemu_test.py --iso build/ciel.iso --mem 8
```

Run QEMU scenarios sequentially because they share the QMP port. Use
`make check` for the full suite. New loader or syscall probes belong under
`tests/userspace/` and are listed in `tests/userspace/probes.mk`.
