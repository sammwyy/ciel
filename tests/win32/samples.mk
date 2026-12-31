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

WIN_EXTRA :=
ifneq ($(WIN_PNG_FIX),)
WIN_EXTRA := repair.exe damaged.png
WIN_TESTS += verify
$(TEST_STAGE)/verify.exe: tests/win32/verify.c
	@mkdir -p $(@D)
	$(WIN_CC) $(WIN_FLAGS) $< -o $@
.PHONY: win-png-source
$(TEST_STAGE)/repair.exe: win-png-source
	@mkdir -p $(@D)
	cmp -s "$(WIN_PNG_FIX)" $@ || cp "$(WIN_PNG_FIX)" $@
$(TEST_STAGE)/damaged.png: tests/win32/itxt.py
	@mkdir -p $(@D)
	python3 $< $@
endif

WIN_TEST_FILES := $(addsuffix .exe,$(WIN_TESTS)) $(WIN_EXTRA)
WIN_TEST_NAME := $(BUILD)/win32-test$(if $(WIN_EXTRA),-png)
WIN_TEST_MEMBERS := $(WIN_TEST_NAME).list
$(WIN_TEST_MEMBERS): $(TEST_MEMBERS) $(addprefix $(TEST_STAGE)/,$(WIN_TEST_FILES)) tests/win32/samples.mk
	(cat $<; printf '%s\n' $(addprefix tests/,$(WIN_TEST_FILES))) | LC_ALL=C sort -u > $@
$(WIN_TEST_NAME).iso: $(TEST_KERNEL) $(WIN_TEST_MEMBERS) $(BUILD)/BOOTX64.EFI $(BUILD)/boot.options \
                          boot/bios/build_image.py boot/bios/loader.asm boot/bios/mbr.asm boot/uefi/esp.py
	python3 boot/bios/build_image.py $(TEST_KERNEL) $(WIN_TEST_MEMBERS) boot/bios/loader.asm \
	    $(@:.iso=-boot.img) --iso $@ --efi $(BUILD)/BOOTX64.EFI $(BOOT_OPTIONS)

.PHONY: win32-check
win32-check: $(WIN_TEST_NAME).iso
	python3 tests/qemu/win32_test.py --iso $< --mem 8 $(if $(WIN_EXTRA),--png)
