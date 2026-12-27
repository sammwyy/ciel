# Ciel agent notes

## Commits
- Keep commits atomic. Use short English subjects in Conventional Commits
  format: `type: description`, e.g. `perf: reduce framebuffer uploads`.
- Choose a lowercase type such as `feat`, `fix`, `perf`, `refactor`, `docs`,
  `test`, `build`, `ci`, `style` or `chore`. Start the description with an
  imperative verb and omit the final period.
- Do not add `Co-authored-by` trailers.

## Build and verify
- `make -j16` builds the kernel, libraries, programs and `build/ciel.iso`.
- `make -j16 build/ciel-test.iso` adds the kernel self-test, SDK examples,
  probes and fixture libraries under `/tests`. Keep them out of `make run`.
- `make test` runs host unit tests; `make check` runs host tests plus the
  standard QEMU suite sequentially. `make check` stops at the
  first failure, so when iterating run the individual
  `tests/qemu/*_test.py` lines from the Makefile's `check` recipe.
- QEMU tests use QMP on port 4455 by default: do not run two at once.
- For storage changes also run `make -j16 storage-test` separately. It uses
  disposable images, dosfstools, mtools and e2fsprogs. Never point the sector
  adapter at an existing user volume. Test persistence with `tools/create_data.py`
  on a new path; the normal ISO does not select a writable disk.
- Keep VFS work on the BSP. `fs_next` borrows an entry until the next call.
  Hold lookup results across ticks with `file_open` or `fs_hold`/`fs_drop`.
  Use `fs_read_at` for ranges, not raw backing pointers. Keep managed roots
  protected even when `/apps` combines factory and on-disk bundles.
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
- `sdk/programs.mk` discovers `apps/<dir>/manifest` and builds `main.c`
  as `/apps/<dir>.app/main.elf`. Use `[app]` with a stable `org.ciel.*` ID,
  `[desktop]` for menu entries and `[commands]` for exports. See `docs/programs.md`.
- `kernel/fs/catalog.c` indexes `/apps` and `~/.apps` at boot and on `refresh`.
  Use `ciel_app_launch`, `ciel_path` and `ciel_spawn` rather than physical
  bundle or profile paths. Keep assets in bundles and mutable state outside.
- Use `make programs` for ring-3 code. The public ABI is in
  `sdk/include/uapi/ciel/`. Generated dependency files track header changes.

## Test scope
- Keep tests for distinct failure modes. Prefer exit status, data round trips
  and process or device events over interface text, pixels and coordinates.
- Run `python3 tests/qemu/qemu_test.py --iso build/ciel.iso --mem 8` for
  desktop integration. Check appearance and layout manually with `make run`.
- Use `--iso build/ciel-test.iso --probes` for the extended desktop scenario.
  Use `vm.run_program("probe")` on that image for a single process. It checks the exit
  status in the new portion of the serial log.
