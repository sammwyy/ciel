# Ciel agent notes

## Build and verify
- `make -j16` builds the kernel, libraries, programs and `build/ciel.iso`.
- `make test` runs host unit tests; `make check` runs host tests plus every
  QEMU scenario sequentially. `make check` stops at the
  first failure, so when iterating run the individual
  `tests/qemu/*_test.py` lines from the Makefile's `check` recipe.
- QEMU tests use QMP on port 4455 by default: do not run two at once.
- Target devices have 4-16 MiB of RAM: keep static buffers small, prefer
  allocating per-window/per-process state on demand, and check `size
  build/ciel.elf` after kernel changes. Test GUI changes at `--mem 8`.

## Icons
- The kernel links `resources/icons/atlas.bin` directly. Keep the full-colour
  BMPs, packed pixels and `desktop/icons.h` in sync; there is no generation
  step. Preserve the Crystal SVG notice and source artwork.
- Userland gets icons through `CIEL_SYS_ICON` (`ciel_canvas_icon`), never a
  linked copy.

## Apps
- GUI programs live in `apps/<id>/main.c` with `manifest.app` beside them
  (name, category, icon, summary, desktop). List the ID once in `GUI_APPS`
  in `sdk/programs.mk`. Ciel sees the pair as `/apps/gui/<id>.elf` and
  `/apps/gui/<id>.app`.
- Use `make programs` for ring-3 code. The public ABI is in
  `sdk/include/uapi/ciel/`. Generated dependency files track header changes.

## Test scope
- Keep tests for distinct failure modes. Prefer exit status, data round trips
  and process or device events over interface text, pixels and coordinates.
- Run `python3 tests/qemu/qemu_test.py --iso build/ciel.iso --mem 8` for
  desktop integration. Check appearance and layout manually with `make run`.
- Use `vm.run_program("probe")` for a single process. It checks the exit
  status in the new portion of the serial log.
