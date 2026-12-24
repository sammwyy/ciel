# Ciel agent notes

## Build and verify
- `make -j16` builds kernel, libc, userland and `build/ciel.iso`.
- `make test` runs host unit tests; `make check` runs host tests plus every
  QEMU scenario sequentially (about 10 minutes). `make check` stops at the
  first failure, so when iterating run the individual
  `tests/qemu/*_test.py` lines from the Makefile's `check` recipe.
- QEMU tests use QMP on port 4455 by default: do not run two at once.
- Target devices have 4-16 MiB of RAM: keep static buffers small, prefer
  allocating per-window/per-process state on demand, and check `size
  build/ciel.elf` after kernel changes. Test GUI changes at `--mem 8`.

## Icons
- Icons are authored as Crystal SVGs in `tools/draw_icons_svg.mjs` (rendered
  via `@resvg/resvg-js` into 32-bit BGRA BMPs with alpha) and committed as
  `resources/icons/<name>[@16|@48].bmp`. After editing run
  `NODE_PATH=<path-to-resvg-node_modules> node tools/draw_icons_svg.mjs resources/icons`.
- `tools/gen_icons.py` builds the palettised kernel atlas at build time.
  Userland gets icons through `CIEL_SYS_ICON` (`ciel_canvas_icon`), never a
  linked copy.

## Apps
- GUI programs are `userland/bin/<app>.c`, listed in `GUI_APPS` in both
  `Makefile` and `userland/bin/Makefile`, with a start-menu manifest in
  `userland/manifests/<app>.app` (name, category, icon, summary, desktop).
- libc objects depend on the uapi headers; if a uapi constant changes and an
  app still behaves the old way, rebuild libc.

## QEMU test helpers
- `tests/qemu/qemu_test.py`: `menu_launch(vm, "<app>")` opens an app via the
  start menu using `MENU_APPS`; keep it in sync with the manifests.
- `screen_ocr.find_text` returns light-on-dark matches before dark-on-light
  ones; pass `region=` when the same word can appear in both (desktop icon
  labels vs. menus/windows).
