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
| `apps/<id>/main.c` | `build/ramfs/gui/<id>.elf` | `/apps/gui/<id>.elf` |
| `apps/<id>/manifest.app` | `build/ramfs/gui/<id>.app` | `/apps/gui/<id>.app` |
| `system/coreutils/cat.c` | `build/ramfs/cat.elf` | `/apps/cat.elf` |
| `sdk/examples/hello.c` | `build/ramfs/hello.elf` | `/apps/hello.elf` |
| `libraries/libimage/bmp.c` | `build/ramfs/lib/libcielbmp.so` | `/apps/lib/libcielbmp.so` |
| `tests/userspace/fdtest.c` | `build/ramfs/fdtest.elf` | `/apps/fdtest.elf` |

The initrd uses an explicit file list. Removing a program from its list
also removes it from the next archive, even if its old binary is still in
the build directory. The regular ISO includes the QEMU probes and loader
fixtures. They have no start-menu entries.

## Add a GUI application

1. Create `apps/<id>/main.c`. Start with [About](../apps/about/main.c) for
   a graphical widget view or [Terminal](../apps/terminal/main.c) for a
   text-cell window. The existing Settings application uses `control_panel`
   as its ID.
2. Put `manifest.app` beside the source. Use a resource name from
   [the icon list](../desktop/icons.h). Add `desktop=1` for a shortcut.
3. Add the ID to `GUI_APPS` in [sdk/programs.mk](../sdk/programs.mk).
   Both the executable and manifest follow from this list.
4. Run `make -j16` and `python3 tests/qemu/isolation_image_test.py`.
   Exercise the window under QEMU with 8 MiB of RAM.

A minimal manifest looks like this.

```ini
name=Notes
category=Accessories
icon=editor
summary=Write a short note
```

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
linker records the library's SONAME. The process loader resolves it from
`/apps/lib/`.

## Test a change

```sh
make -j16
make test
python3 tests/qemu/isolation_image_test.py
python3 tests/qemu/surface_widget_test.py --iso build/ciel.iso --mem 8
```

Run QEMU scenarios sequentially because they share the QMP port. Use
`make check` for the full suite. New loader or syscall probes belong under
`tests/userspace/` and are listed in `tests/userspace/probes.mk`.
