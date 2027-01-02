# Ring-3 builds use only published ABI and library headers.
shared_inputs = $(strip $(foreach f,$^,$(if $(or $(filter %.so,$f),$(findstring .so.,$(notdir $f))),$f)))
USER_OBJ := $(BUILD)/obj
USER_LIB := $(BUILD)/lib
STAGE := $(BUILD)/rootfs
SHARED := $(STAGE)/system/lib
TEST_STAGE := $(STAGE)/tests
TEST_LIB := $(TEST_STAGE)/lib
CRT := $(USER_OBJ)/sdk/crt/$(ARCH)/crt0.o
USER_SCRIPT := sdk/linker/$(ARCH).ld
STATIC_SCRIPT := sdk/linker/static-$(ARCH).ld
USER_CFLAGS := -m32 -march=i586 -std=gnu11 -O2 -ffreestanding -fno-builtin \
               -fno-stack-protector -fno-asynchronous-unwind-tables \
               -mno-sse -mno-sse2 -Wall -Wextra -MMD -MP \
               -Isdk/include/uapi -Ilibraries/libc/include -Ilibraries/libciel/include \
               -Ilibraries/libgfx/include -Ilibraries/libfont/include -Ilibraries/libui/include -Ilibraries/libtext/include \
               -Ilibraries/libgameng/include -Ilibraries/libgl/include \
               -Ilibraries/libimage/include -Ilibraries/libpng/include -Ilibraries/libjpeg/include \
               -Ilibraries/libaudio/include -Ilibraries/libmidi/include -Ilibraries/media/include \
               -Ilibraries/libtls/include -Ilibraries/libcrypto/include -Ilibraries/libhttp/include \
               -Ilibraries/libdeflate/include -Ilibraries/archive/include -Ilibraries/libpe32/include \
               -Ilibraries/libini/include -Ilibraries/libjson/include -Ilibraries/libxml/include \
               -Ilibraries/libhtml/include -Ilibraries/libcss/include -Ilibraries/libpdf/include -Ilibraries/liboffice/include
USER_LDFLAGS := -m elf_i386 -nostdlib -z noexecstack --build-id=none
USER_CFLAGS += -DCIEL_WINRUN=$(WINRUN) -DCIEL_DESKTOP=$(DESKTOP)
ifeq ($(PROFILE),debug)
USER_CFLAGS += -g -Og
define save_debug
	@mkdir -p $(BUILD)/symbols/$(@D:$(STAGE)/%=%)
	$(OBJCOPY) --only-keep-debug $@ $(BUILD)/symbols/$(@:$(STAGE)/%=%).debug
	$(OBJCOPY) --strip-debug $@
endef
endif
USER_RULES := sdk/programs.mk libraries/libraries.mk libraries/codecs.mk tests/userspace/probes.mk

$(CRT): sdk/crt/$(ARCH)/crt0.S sdk/programs.mk
	@mkdir -p $(@D)
	$(CC) -m32 -MMD -MP -Isdk/include/uapi -c $< -o $@

$(USER_OBJ)/%.o: %.c $(USER_RULES)
	@mkdir -p $(@D)
	$(CC) $(USER_CFLAGS) -fno-pic -fno-pie -c $< -o $@

$(USER_OBJ)/pic/%.o: %.c $(USER_RULES)
	@mkdir -p $(@D)
	$(CC) $(USER_CFLAGS) -fPIC -c $< -o $@

include libraries/libraries.mk
include tests/userspace/probes.mk

# Source directories determine physical names, never application identities.
SURFTABLE_DIR ?= $(if $(wildcard apps/surftable/manifest),apps/surftable,../surftable)
SURFTABLE_APP := $(STAGE)/apps/surftable.app
MAIN_MANIFESTS := $(patsubst apps/%/manifest,$(STAGE)/apps/%.app/manifest,\
                    $(filter-out apps/surftable/manifest,$(wildcard apps/*/manifest)))
MANIFESTS := $(MAIN_MANIFESTS) $(SURFTABLE_APP)/manifest
MAIN_ELFS := $(patsubst %/manifest,%/main.elf,$(MAIN_MANIFESTS))
APP_ELFS := $(MAIN_ELFS) $(SURFTABLE_APP)/surftable.elf $(SURFTABLE_APP)/fetch.elf
COREUTILS := corebox netutils shell svcmgr service desktop file_dialog dialog
GAMES := snake prism floe
CARD_GAMES := klondike spider freecell
BOARD_GAMES := minefield boxshift mahjong chess $(CARD_GAMES)
DEMOS := hello_triangle hello_cube fractals shaders nyancat
PROFILE_EXCLUDE := $(if $(filter 0,$(WINRUN)),winrun)
ifeq ($(PROFILE),desktop)
PROFILE_EXCLUDE += $(GAMES) $(BOARD_GAMES) $(DEMOS) surftable
else ifeq ($(PROFILE),minimal)
COREUTILS := corebox netutils shell svcmgr service
MANIFESTS := $(filter $(STAGE)/apps/winrun.app/%,$(MANIFESTS))
APP_ELFS := $(filter $(STAGE)/apps/winrun.app/%,$(APP_ELFS))
endif
OMIT_BUNDLES := $(addprefix $(STAGE)/apps/,$(addsuffix .app/%,$(PROFILE_EXCLUDE)))
MANIFESTS := $(filter-out $(OMIT_BUNDLES),$(MANIFESTS))
APP_ELFS := $(filter-out $(OMIT_BUNDLES),$(APP_ELFS))
EXAMPLES := hello pcm_demo
UTIL_ELFS := $(addprefix $(STAGE)/system/bin/,$(addsuffix .elf,$(COREUTILS)))
EXAMPLE_ELFS := $(addprefix $(TEST_STAGE)/,$(addsuffix .elf,$(EXAMPLES)))
PROGRAMS := $(UTIL_ELFS) $(EXAMPLE_ELFS) $(PROBE_ELFS) $(APP_ELFS)
SHARED_LIBS := $(MEDIA_LIBS) $(WIN_LIBS) $(PROBE_LIBS)

$(MAIN_MANIFESTS): $(STAGE)/apps/%.app/manifest: apps/%/manifest sdk/programs.mk
	@mkdir -p $(@D)
	$(if $(BASE_FORMAT),sed -e 's/^extensions=.*/extensions=$(BASE_FORMAT)/' -e 's|^mime=.*|mime=$(BASE_MIME)|' $< > $@,cp $< $@)

$(MAIN_ELFS): $(STAGE)/apps/%.app/main.elf: $(USER_OBJ)/apps/%/main.o $(UI_SHARED)
$(USER_OBJ)/apps/winrun/%.o: private USER_CFLAGS += -Ilibraries/libc/standard -Os
$(USER_OBJ)/apps/winrun/entry.o: apps/winrun/entry.S
	@mkdir -p $(@D)
	$(CC) -m32 -c $< -o $@
$(STAGE)/apps/winrun.app/main.elf: $(USER_OBJ)/apps/winrun/entry.o $(USER_OBJ)/apps/winrun/settings.o \
                                   $(SHARED)/libpe32.so.1
GAME_ASSETS := $(addprefix $(STAGE)/apps/,$(addsuffix .app/assets,$(GAMES)))
$(addprefix $(STAGE)/apps/,$(addsuffix .app/main.elf,$(GAMES))): \
    $(SHARED)/libarcade.so.1 $(SHARED)/libmidi.so.1
$(foreach name,$(GAMES),$(USER_OBJ)/apps/$(name)/%.o): private USER_CFLAGS += -Os -Iapps/arcade -Ilibraries/libc/standard
SKY_BANK := $(STAGE)/system/sounds/sky.sf2
$(SKY_BANK): third_party/2mgm/2MGM.sf2
	@mkdir -p $(@D)
	cp $< $@
SKY_LICENSE := $(STAGE)/system/docs/2mgm.txt
$(SKY_LICENSE): third_party/2mgm/COPYING
	@mkdir -p $(@D)
	cp $< $@
$(addsuffix /theme.mid,$(GAME_ASSETS)): $(STAGE)/apps/%.app/assets/theme.mid: tools/arcade_music.py
	@mkdir -p $(@D)
	python3 $< $* $@
$(addsuffix /icon.bmp,$(GAME_ASSETS)): $(STAGE)/apps/%.app/assets/icon.bmp: apps/%/icon.bmp
	@mkdir -p $(@D)
	cp $< $@
ARCADE_FILES := $(SKY_BANK) $(SKY_LICENSE) $(addsuffix /theme.mid,$(GAME_ASSETS)) $(addsuffix /icon.bmp,$(GAME_ASSETS))
$(addprefix $(STAGE)/apps/,$(addsuffix .app/main.elf,$(BOARD_GAMES))): \
    $(SHARED)/libgameng.so.1 $(SHARED)/libmidi.so.1
$(foreach name,$(BOARD_GAMES),$(USER_OBJ)/apps/$(name)/%.o): private USER_CFLAGS += -Os -Ilibraries/libc/standard
BOARD_ICONS := $(addprefix $(STAGE)/apps/,$(addsuffix .app/assets/icon.bmp,$(BOARD_GAMES)))
$(BOARD_ICONS): $(STAGE)/apps/%.app/assets/icon.bmp: apps/%/icon.bmp
	@mkdir -p $(@D)
	cp $< $@
ARCADE_FILES += $(BOARD_ICONS)
$(addprefix $(STAGE)/apps/,$(addsuffix .app/main.elf,$(DEMOS))): \
    $(SHARED)/libgl.so.1 $(SHARED)/libmath.so.1
$(STAGE)/apps/nyancat.app/main.elf: $(SHARED)/libmidi.so.1
$(foreach name,$(DEMOS),$(USER_OBJ)/apps/$(name)/%.o): private USER_CFLAGS += -O2 -Ilibraries/libc/standard
DEMO_ICONS := $(addprefix $(STAGE)/apps/,$(addsuffix .app/assets/icon.bmp,$(DEMOS)))
$(DEMO_ICONS): $(STAGE)/apps/%.app/assets/icon.bmp: apps/%/icon.bmp
	@mkdir -p $(@D)
	cp $< $@
$(STAGE)/apps/nyancat.app/assets/theme.mid: tools/arcade_music.py
	@mkdir -p $(@D)
	python3 $< nyancat $@
ARCADE_FILES += $(DEMO_ICONS) $(STAGE)/apps/nyancat.app/assets/theme.mid
CUSTOM_ICON_APPS := library archiver font_viewer installer updater $(if $(filter 1,$(WINRUN)),winrun)
CUSTOM_APP_ICONS := $(addprefix $(STAGE)/apps/,$(addsuffix .app/assets/icon.bmp,$(CUSTOM_ICON_APPS)))
$(CUSTOM_APP_ICONS): $(STAGE)/apps/%.app/assets/icon.bmp: apps/%/icon.bmp
	@mkdir -p $(@D)
	cp $< $@
$(USER_OBJ)/apps/control_panel/wireless.o: private USER_CFLAGS += -Ithird_party/bearssl/inc
$(USER_OBJ)/apps/control_panel/background.o $(USER_OBJ)/apps/control_panel/network.o: private USER_CFLAGS += -Ilibraries/libc/standard -Os
$(STAGE)/apps/control_panel.app/main.elf: $(USER_OBJ)/apps/control_panel/display.o \
                                         $(USER_OBJ)/apps/control_panel/wireless.o $(SHARED)/libcrypto.so.1 \
                                         $(USER_OBJ)/apps/control_panel/panel.o $(USER_OBJ)/apps/control_panel/power.o \
                                         $(USER_OBJ)/apps/control_panel/background.o $(USER_OBJ)/apps/control_panel/taskbar.o \
                                         $(USER_OBJ)/apps/control_panel/network.o $(SHARED)/libimage.so.1 \
                                         $(SHARED)/libhttp.so.1 $(SHARED)/libtls.so.1
$(STAGE)/apps/diskman.app/main.elf: $(addprefix $(USER_OBJ)/apps/diskman/,volumes.o cli.o view.o) $(SHARED)/libdiskfmt.so.1
$(STAGE)/apps/installer.app/main.elf: $(SHARED)/libdiskfmt.so.1
$(STAGE)/apps/updater.app/main.elf: $(SHARED)/libdiskfmt.so.1
$(USER_OBJ)/apps/taskmgr/stats.o: private USER_CFLAGS += -Ilibraries/libc/standard
$(STAGE)/apps/taskmgr.app/main.elf: $(USER_OBJ)/apps/taskmgr/stats.o $(USER_OBJ)/apps/taskmgr/view.o $(USER_OBJ)/apps/taskmgr/memory.o $(USER_OBJ)/apps/taskmgr/monitor.o
$(STAGE)/apps/explorer.app/main.elf: $(USER_OBJ)/apps/explorer/view.o $(USER_OBJ)/apps/explorer/details.o
$(USER_OBJ)/system/%.o: USER_CFLAGS += -Os -Isystem/shell/include -Ilibraries/libc/standard \
    -nostdinc -isystem $(CC_HEADERS) -ffunction-sections -fdata-sections
$(UTIL_ELFS) $(APP_ELFS): private USER_LDFLAGS += --gc-sections
$(STAGE)/system/bin/corebox.elf: $(patsubst %.c,$(USER_OBJ)/%.o,$(wildcard system/coreutils/*.c)) \
                                  $(USER_OBJ)/system/shell/regex.o
$(USER_OBJ)/system/netutils/wifi.o: private USER_CFLAGS += -Ithird_party/bearssl/inc
$(STAGE)/system/bin/netutils.elf: $(addprefix $(USER_OBJ)/system/netutils/,main.o http.o wifi.o) \
                                 $(HTTP_LINK) $(if $(filter-out minimal,$(PROFILE)),$(SHARED)/libcrypto.so.1)
$(STAGE)/system/bin/file_dialog.elf: $(USER_OBJ)/system/file_dialog.o $(UI_SHARED)
$(STAGE)/system/bin/dialog.elf: $(USER_OBJ)/system/dialog.o $(UI_SHARED)
$(STAGE)/system/bin/svcmgr.elf: $(USER_OBJ)/system/services/svcmgr.o
$(STAGE)/system/bin/service.elf: $(USER_OBJ)/system/services/service.o
DESKTOP_R3_SRCS := $(filter-out desktop/compositor/chrome.c desktop/session/login.c desktop/shell/disk_prompt.c,\
                     $(wildcard desktop/compositor/*.c desktop/launcher/*.c desktop/session/*.c \
                                desktop/shell/*.c desktop/window_manager/*.c desktop/platform/*.c)) \
                     resources/font8x16.c
DESKTOP_R3_OBJS := $(patsubst %.c,$(USER_OBJ)/%.o,$(DESKTOP_R3_SRCS))
$(DESKTOP_R3_OBJS): private USER_CFLAGS := -m32 -march=i586 -std=gnu11 -Os -ffreestanding -fno-builtin \
    -fno-stack-protector -fno-asynchronous-unwind-tables -mno-sse -mno-sse2 -Wall -Wextra -MMD -MP \
    -ffunction-sections -fdata-sections -DCIEL_RING3_DESKTOP=1 -nostdinc -isystem $(CC_HEADERS) \
    -Idesktop/platform/include -Idesktop/include -Isdk/include -Isdk/include/uapi \
    -Ilibraries/libc/standard -Ilibraries/libc/include -Ilibraries/libciel/include
$(STAGE)/system/bin/desktop.elf: $(DESKTOP_R3_OBJS)
$(STAGE)/system/bin/shell.elf: $(addprefix $(USER_OBJ)/system/shell/,shell.o parse.o commands.o stream.o)
$(EXAMPLE_ELFS): $(TEST_STAGE)/%.elf: $(USER_OBJ)/sdk/examples/%.o
$(PROBE_ELFS): $(TEST_STAGE)/%.elf: $(USER_OBJ)/tests/userspace/%.o
$(TEST_STAGE)/surfaceprobe.elf: $(UI_LIBS)

RAW_ELFS := $(TEST_STAGE)/hello.elf \
            $(addprefix $(TEST_STAGE)/,$(addsuffix .elf,$(RAW_PROBES)))
$(UTIL_ELFS) $(APP_ELFS): $(CRT) $(RUNTIME_SHARED) $(LIBGCC)
$(filter-out $(RAW_ELFS) $(UTIL_ELFS) $(APP_ELFS),$(PROGRAMS)): $(CRT) $(STATIC_LIBS) $(LIBGCC)

$(USER_OBJ)/apps/image_viewer/%.o: private USER_CFLAGS += -Ilibraries/libc/standard -Os
$(USER_OBJ)/apps/font_viewer/%.o: private USER_CFLAGS += -Ilibraries/libc/standard -Os
$(STAGE)/apps/image_viewer.app/main.elf: $(USER_OBJ)/apps/image_viewer/picture.o $(SHARED)/libimage.so.1
$(USER_OBJ)/apps/document_viewer/%.o: private USER_CFLAGS += -Ilibraries/libc/standard -Os
$(STAGE)/apps/document_viewer.app/main.elf: $(USER_OBJ)/apps/document_viewer/document.o \
    $(SHARED)/libpdf.so.1 $(SHARED)/liboffice.so.1 $(SHARED)/libxml.so.1 $(SHARED)/libarchive.so.1 \
    $(SHARED)/libimage.so.1 $(CODEC_LINK) $(SHARED)/libdeflate.so.1 $(SHARED)/libcrypto.so.1
$(STAGE)/apps/document_viewer.app/assets/%: apps/document_viewer/%
	@mkdir -p $(@D)
	cp $< $@
$(USER_OBJ)/apps/brush/%.o: private USER_CFLAGS += -Ilibraries/libc/standard -Os -ffunction-sections -fdata-sections
$(STAGE)/apps/brush.app/main.elf: $(addprefix $(USER_OBJ)/apps/brush/,paint.o export.o files.o view.o colors.o) \
    $(SHARED)/libimage.so.1 $(SHARED)/libdeflate.so.1
$(STAGE)/apps/brush.app/assets/%: apps/brush/%
	@mkdir -p $(@D)
	cp $< $@
# Switching checkouts must also work when the new sources have older mtimes.
SURFTABLE_SOURCE := $(BUILD)/surftable.source
SURFTABLE_OBJ := $(USER_OBJ)/surftable/$(if $(filter apps/surftable,$(SURFTABLE_DIR)),bundled,external)
.PHONY: surftable-source
$(SURFTABLE_SOURCE): surftable-source
	@mkdir -p $(@D)
	@echo "$(abspath $(SURFTABLE_DIR))" > $@.tmp
	@cmp -s $@.tmp $@ || mv $@.tmp $@
$(SURFTABLE_APP)/manifest: $(SURFTABLE_DIR)/manifest $(SURFTABLE_SOURCE)
	@mkdir -p $(@D)
	cp $< $@
$(SURFTABLE_OBJ)/%.o: $(SURFTABLE_DIR)/%.c $(SURFTABLE_SOURCE) $(USER_RULES)
	@mkdir -p $(@D)
	$(CC) $(USER_CFLAGS) -Ilibraries/libc/standard -Os -ffunction-sections -fdata-sections -fno-pic -fno-pie -c $< -o $@
$(SURFTABLE_APP)/surftable.elf: $(addprefix $(SURFTABLE_OBJ)/,main.o document.o resource.o forms.o pictures.o player.o) \
    $(UI_SHARED) $(SHARED)/libhtml.so.1 $(SHARED)/libimage.so.1 $(SHARED)/libaudio.so.1
$(SURFTABLE_APP)/fetch.elf: $(SURFTABLE_OBJ)/fetch.o $(HTTP_LINK)
$(USER_OBJ)/apps/archiver/%.o: private USER_CFLAGS += -Ilibraries/libc/standard -Os -ffunction-sections -fdata-sections
$(STAGE)/apps/archiver.app/main.elf: $(USER_OBJ)/apps/archiver/archive_ops.o $(USER_OBJ)/apps/archiver/view.o \
                                     $(SHARED)/libarchive.so.1 $(CODEC_LINK) \
                                     $(SHARED)/libdeflate.so.1 $(SHARED)/libcrypto.so.1
$(STAGE)/apps/editor.app/main.elf: $(USER_OBJ)/apps/editor/draft.o $(SHARED)/libtext.so.1
$(STAGE)/apps/media_player.app/main.elf: $(SHARED)/libaudio.so.1 $(SHARED)/libimage.so.1 $(SHARED)/libmedia.so.1 \
    $(addprefix $(USER_OBJ)/apps/media_player/,library.o playback.o view.o)
$(USER_OBJ)/apps/library/main.o: private USER_CFLAGS += -Os -Ilibraries/libc/standard -Ilibraries/libpkg -DCIEL_TARGET='"$(ARCH)"'
$(STAGE)/apps/library.app/main.elf: $(SHARED)/libpkg.so.1 $(SHARED)/libarchive.so.1 $(HTTP_LINK) \
    $(SHARED)/libdeflate.so.1 $(SHARED)/libcrypto.so.1
$(APP_ELFS) $(UTIL_ELFS): HASH_STYLE := sysv

# The loader resolves imports from DSOs, never from the executable. Avoid
# spending its bounded symbol table on archive definitions shared with DSOs.
$(PROGRAMS): private USER_LDFLAGS += --exclude-libs ALL
$(PROGRAMS): $(USER_SCRIPT) $(STATIC_SCRIPT) $(USER_RULES)
	@mkdir -p $(@D)
	$(LD) $(USER_LDFLAGS) -T $(if $(shared_inputs),$(USER_SCRIPT),$(STATIC_SCRIPT)) -o $@ \
		$(if $(shared_inputs),-z now --no-dynamic-linker --hash-style=$(HASH_STYLE) -rpath-link $(dir $(firstword $(shared_inputs))) -rpath-link $(SHARED)) \
		$(filter $(CRT),$^) $(filter-out $(CRT),$(filter %.o,$^)) \
		--start-group $(filter %.a,$^) --end-group $(shared_inputs)
	$(save_debug)

HASH_STYLE := gnu
$(SHARED_LIBS): $(USER_RULES)
	@mkdir -p $(@D)
	$(LD) $(USER_LDFLAGS) -shared -z now -z defs --hash-style=$(HASH_STYLE) \
		-rpath-link $(SHARED) -soname $(@F) $(addprefix --version-script=,$(filter %.map,$^)) \
		-o $@ $(filter %.o,$^) $(shared_inputs) $(filter %.a,$^)
	$(save_debug)

.PHONY: programs
programs: $(PROGRAMS) $(MANIFESTS) $(SHARED_LIBS) $(CUSTOM_APP_ICONS) $(if $(filter-out minimal desktop,$(PROFILE)),$(ARCADE_FILES)) sdk

.PHONY: sdk
.PHONY: unicode-sdk
UCD ?= /usr/share/unicode/ucd
unicode-sdk: $(BUILD)/sysroot/usr/lib/libunicode.a
$(BUILD)/generated/unicode_tables.h: tools/unicode_tables.py $(addprefix $(UCD)/,UnicodeData.txt EastAsianWidth.txt PropList.txt)
	@mkdir -p $(@D)
	python3 $< "$(UCD)" > $@.tmp && mv $@.tmp $@
$(BUILD)/generated/unicode_sequences.h: tools/unicode_sequences.py tools/unicode_tables.py \
    $(addprefix $(UCD)/,UnicodeData.txt DerivedNormalizationProps.txt DerivedCoreProperties.txt \
                       auxiliary/GraphemeBreakProperty.txt emoji/emoji-data.txt)
	@mkdir -p $(@D)
	python3 $< "$(UCD)" > $@.tmp && mv $@.tmp $@
ifneq ($(filter 1,$(GRAPHEMES) $(UNICODE_PROBE)),)
$(BUILD)/generated/unicode_breaks.h: tools/unicode_sequences.py tools/unicode_tables.py \
    $(addprefix $(UCD)/,DerivedCoreProperties.txt auxiliary/GraphemeBreakProperty.txt emoji/emoji-data.txt)
	@mkdir -p $(@D)
	python3 $< "$(UCD)" --breaks > $@.tmp && mv $@.tmp $@
$(USER_OBJ)/libraries/libc/text.o $(USER_OBJ)/pic/libraries/libc/text.o: $(BUILD)/generated/unicode_breaks.h
$(USER_OBJ)/libraries/libc/text.o $(USER_OBJ)/pic/libraries/libc/text.o: private USER_CFLAGS += -DCIEL_GRAPHEMES -I$(BUILD)/generated
endif
$(BUILD)/sysroot/usr/lib/libunicode.a: libraries/libc/unicode.c libraries/libc/sequences.c libraries/libc/grapheme.h \
    $(BUILD)/generated/unicode_tables.h $(BUILD)/generated/unicode_sequences.h $(BUILD)/sysroot/.ready
	CIEL_BUILD=$(abspath $(BUILD)) sdk/i686-ciel-gcc -Os -I$(BUILD)/generated -c $< -o $(BUILD)/unicode.o
	CIEL_BUILD=$(abspath $(BUILD)) sdk/i686-ciel-gcc -Os -I$(BUILD)/generated -c libraries/libc/sequences.c -o $(BUILD)/sequences.o
	ar rcs $@ $(BUILD)/unicode.o $(BUILD)/sequences.o

.PHONY: cxx-sdk
cxx-sdk: $(BUILD)/sysroot/usr/lib/libcielcxx.a
$(BUILD)/sysroot/usr/lib/libcielcxx.a: libraries/libcxx/runtime.cpp sdk/i686-ciel-clang++ $(BUILD)/sysroot/.ready $(wildcard libraries/libcxx/include/*)
	@mkdir -p $(BUILD)/sysroot/usr/include/c++
	@cp libraries/libcxx/include/* $(BUILD)/sysroot/usr/include/c++/
	CIEL_BUILD=$(abspath $(BUILD)) bash sdk/i686-ciel-clang++ -Os -c $< -o $(BUILD)/cxx-runtime.o
	ar rcs $@ $(BUILD)/cxx-runtime.o
SDK_ROOT := $(BUILD)/sysroot
SDK_HEADERS := sdk/include/uapi libraries/libc/standard $(if $(WIN_LIBS),libraries/libpe32/include) \
    $(addsuffix /include,$(addprefix libraries/,libc libciel libgfx libfont libui libtext libgameng libimage libpng libjpeg libaudio \
        libcrypto libtls libhttp media libdeflate libbzip2 liblzma libzstd archive libini libjson libxml libhtml libcss libmidi libpdf liboffice)) third_party/bearssl/inc
SDK_INPUTS := $(CRT) $(STATIC_SCRIPT) $(USER_SCRIPT) $(STATIC_LIBS) $(UI_LIBS) $(USER_LIB)/libgameng.a $(MEDIA_LIBS) $(USER_LIB)/libdl.a $(USER_LIB)/libtext.a \
     $(USER_LIB)/libcrypto.a $(USER_LIB)/libtls.a $(USER_LIB)/libhttp.a $(PACK_LIBS) $(DATA_LIBS) \
     $(USER_LIB)/libbmp.a $(USER_LIB)/libpng.a $(USER_LIB)/libjpeg.a \
     $(USER_LIB)/libmath.a $(USER_LIB)/libm.a $(USER_LIB)/libm.so $(SDK_NAMES)
SDK_READY := $(SDK_ROOT)/.ready
sdk: $(SDK_READY)
$(SDK_PROBES): $(SDK_READY)
$(SDK_READY): $(SDK_INPUTS) $(USER_RULES) $(shell find $(SDK_HEADERS) -name '*.h')
	@mkdir -p $(@D)/usr/include $(@D)/usr/lib
	@for dir in $(SDK_HEADERS); do cp -R "$$dir/." $(@D)/usr/include/ || exit 1; done
	@cp $(SDK_INPUTS) $(@D)/usr/lib/
	@touch $@

-include $(shell find $(USER_OBJ) -name '*.d' 2>/dev/null)
