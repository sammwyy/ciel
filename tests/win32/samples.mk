# Optional cross-compiler integration suite. Normal test builds need no MinGW.
MINGW ?= i686-w64-mingw32
WIN_CC := $(MINGW)-gcc
WIN_FLAGS := -Os -march=i586 -s -Wl,--no-insert-timestamp,--dynamicbase
WIN_TESTS := console msabi drawing controls profile devices surfaces
$(TEST_STAGE)/surfaces.exe: tests/win32/surfaces.c
	@mkdir -p $(@D)
	$(WIN_CC) $(WIN_FLAGS) $< -lddraw -o $@
$(TEST_STAGE)/devices.exe: tests/win32/devices.c
	@mkdir -p $(@D)
	$(WIN_CC) $(WIN_FLAGS) $< -lws2_32 -lwinmm -o $@
$(TEST_STAGE)/profile.exe: tests/win32/profile.c
	@mkdir -p $(@D)
	$(WIN_CC) $(WIN_FLAGS) $< -ladvapi32 -lshell32 -o $@
$(TEST_STAGE)/controls.exe: tests/win32/controls.c tests/win32/controls.rc
	@mkdir -p $(@D)
	$(MINGW)-windres -O coff tests/win32/controls.rc $(BUILD)/controls.obj
	$(WIN_CC) $(WIN_FLAGS) $< $(BUILD)/controls.obj -lgdi32 -luser32 -o $@
$(TEST_STAGE)/drawing.exe: tests/win32/drawing.c
	@mkdir -p $(@D)
	$(WIN_CC) $(WIN_FLAGS) $< -lgdi32 -o $@
$(TEST_STAGE)/console.exe: tests/win32/console.c
	@mkdir -p $(@D)
	$(WIN_CC) $(WIN_FLAGS) $< -o $@
$(TEST_STAGE)/msabi.exe: tests/win32/msabi.c
	@mkdir -p $(@D)
	clang -target i686-pc-windows-msvc -fms-compatibility-version=12 -Os -c $< -o $(BUILD)/msabi.obj
	$(WIN_CC) -nostdlib $(WIN_FLAGS) -Wl,-e,_mainCRTStartup $(BUILD)/msabi.obj -lkernel32 -lmsvcrt -o $@

WIN_TEST_MEMBERS := $(BUILD)/win32-test.list
$(WIN_TEST_MEMBERS): $(TEST_MEMBERS) $(addprefix $(TEST_STAGE)/,$(addsuffix .exe,$(WIN_TESTS))) tests/win32/samples.mk
	(cat $<; printf '%s\n' $(addprefix tests/,$(addsuffix .exe,$(WIN_TESTS)))) | LC_ALL=C sort -u > $@
$(BUILD)/win32-test.iso: $(TEST_KERNEL) $(WIN_TEST_MEMBERS) $(BUILD)/BOOTX64.EFI $(BUILD)/boot.options \
                          boot/bios/build_image.py boot/bios/loader.asm boot/bios/mbr.asm boot/uefi/esp.py
	python3 boot/bios/build_image.py $(TEST_KERNEL) $(WIN_TEST_MEMBERS) boot/bios/loader.asm \
	    $(@:.iso=-boot.img) --iso $@ --efi $(BUILD)/BOOTX64.EFI $(BOOT_OPTIONS)

.PHONY: win32-check
win32-check: $(BUILD)/win32-test.iso
	python3 tests/qemu/win32_test.py --iso $< --mem 8
