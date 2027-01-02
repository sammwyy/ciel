# =====================================================================
#  Ciel - top level build
#
#  make            build the kernel and the bootable ISO image
#  make run        launch Ciel in QEMU (limited early-2000s profile: 256 MiB, 1 CPU, 8 MiB VRAM)
#  make runhigh    launch Ciel in QEMU (max profile: 4 GiB, all cores, KVM, VirGL 3D+2D)
#  make run-serial launch with the kernel log multiplexed onto stdout
#  make runvnc     launch QEMU serving the display over VNC (127.0.0.1:0)
#  make vncweb     launch QEMU with password-protected VNC in a web browser
#  make usb-image  create/reuse the FAT32 USB development image
#  make test       build and run the host-side unit tests
#  make check      host unit tests + automated QEMU boot/GUI and text tests
#  make clean      remove build products
# =====================================================================

.DEFAULT_GOAL := all

NAME      := ciel
BUILD     := build
PROFILE   ?= release
E1000     ?= module
ifneq ($(words $(PROFILE)),1)
$(error expected one PROFILE)
endif
ifeq ($(filter release debug test minimal desktop full,$(PROFILE)),)
$(error unknown PROFILE)
endif
DESKTOP := $(if $(filter minimal,$(PROFILE)),0,1)
WINRUN ?= $(DESKTOP)
ifneq ($(WINRUN),0)
ifneq ($(WINRUN),1)
$(error WINRUN must be 0 or 1)
endif
endif
ifneq ($(PROFILE),release)
BUILD := build/$(PROFILE)
endif
ifneq ($(WINRUN),$(DESKTOP))
BUILD := $(BUILD)/winrun-$(WINRUN)
endif
ifeq ($(ZRAM),1)
BUILD := $(BUILD)/zram
endif
ifeq ($(E1000),builtin)
BUILD := $(BUILD)/builtin
else ifneq ($(E1000),module)
$(error E1000 must be module or builtin)
endif
KERNEL    := $(BUILD)/$(NAME).elf
TEST_KERNEL := $(BUILD)/$(NAME)-test.elf
ISO       := $(BUILD)/$(NAME).iso
TEST_ISO  := $(BUILD)/$(NAME)-test.iso
BOOT_IMAGE := $(BUILD)/ciel-boot.img

# Selects which kernel/arch/<ARCH> subtree gets built, e.g. `make ARCH=arm`.
# Only x86 exists today; CPU bring-up, page tables and the boot stub live
# under an <ARCH> directory so a future port adds a sibling tree instead of
# touching this one. Drivers live under kernel/drivers/<class>/; each
# architecture picks the ones it builds in kernel/arch/<ARCH>/drivers.mk.
ARCH      := x86
ifeq ($(wildcard kernel/arch/$(ARCH)),)
$(error unknown ARCH '$(ARCH)' - no kernel/arch/$(ARCH) directory)
endif
include kernel/arch/$(ARCH)/drivers.mk
ifeq ($(E1000),module)
NET_DRIVERS := e1000 e100 pcnet realtek 3c59x rhine b44 nforce-net cdc-ether asix rtl8152
PCM_DRIVERS := ac97-intel ac97-via es137x hda sb16 usb-audio
VIDEO_DRIVERS := svga vbva virtio_gpu rage128 radeon
ARCH_DRIVERS := $(filter-out $(addprefix video/,$(addsuffix .c,$(VIDEO_DRIVERS))),$(ARCH_DRIVERS))
ARCH_DRIVERS := $(filter-out $(addprefix audio/,$(addsuffix .c,$(PCM_DRIVERS))),$(ARCH_DRIVERS))
ARCH_DRIVERS := $(filter-out $(addprefix net/,$(addsuffix .c,$(NET_DRIVERS))),$(ARCH_DRIVERS))
endif

# --- toolchain --------------------------------------------------------
CC        := gcc
LD        := ld
OBJCOPY   := objcopy

KERNEL_INCLUDES := -Ikernel/include -Ikernel/arch/$(ARCH)/include -Isdk/include -Iboot/common/include -Ithird_party/fatfs
INCLUDES := $(KERNEL_INCLUDES) -Idesktop/include

# Freestanding 32-bit code: no libc, no SSE/MMX,
# no PIC, and no stack protector.  -mgeneral-regs-only keeps the compiler
# from using vector registers inside interrupt paths.
CFLAGS := -m32 -march=i586 -std=gnu11 -Os -g -ffunction-sections -fdata-sections \
          -ffreestanding -fno-builtin -fno-stack-protector -fno-common \
          -fno-pic -fno-pie -fno-asynchronous-unwind-tables \
          -mno-red-zone -mno-mmx -mno-sse -mno-sse2 -mgeneral-regs-only \
          -Wall -Wextra -Wno-unused-parameter -Wno-address-of-packed-member \
          $(INCLUDES)
ASFLAGS := -m32 -g $(KERNEL_INCLUDES)
ifeq ($(ZRAM),1)
CFLAGS += -DCIEL_ZRAM
endif
ifeq ($(ARCH),x86)
CFLAGS += -DCIEL_DEMAND_TEXT
endif
ifeq ($(PROFILE),debug)
CFLAGS += -Og -DCIEL_DEBUG
endif
# Keep the generated header directory stable in DWARF across staging trees.
DEBUG_HEADERS ?= $(if $(filter release,$(PROFILE)),build,$(BUILD))/generated
CFLAGS += -fdebug-prefix-map=$(BUILD)/generated=$(DEBUG_HEADERS)
ifeq ($(E1000),builtin)
CFLAGS += -DCIEL_NO_MODULES
endif
LDFLAGS := -m elf_i386 -T kernel/arch/$(ARCH)/linker.ld -nostdlib -z noexecstack \
           --build-id=none --gc-sections
LIBGCC  := $(shell $(CC) -m32 -print-libgcc-file-name)

# --- sources ----------------------------------------------------------
# kernel/core, sched, proc, fs, gfx, lib, mm and net hold no
# arch-specific code - they build for every target. ARCH_DRIVERS (from
# kernel/arch/$(ARCH)/drivers.mk) selects files under kernel/drivers/.
# tests/kernel holds the in-kernel self-test.
# Everything under kernel/arch/$(ARCH) is that target's own: CPU/platform
# bring-up, page tables and the boot stub.
KERNEL_CRYPTO := $(addprefix third_party/bearssl/src/,rand/hmac_drbg.c mac/hmac.c hash/sha2small.c \
                  codec/dec32be.c codec/enc32be.c codec/ccopy.c ec/ec_p256_m31.c)
$(patsubst %.c,$(BUILD)/%.c.o,$(KERNEL_CRYPTO)) $(BUILD)/kernel/core/random.c.o \
$(BUILD)/kernel/drivers/char/tpm_session.c.o: private CFLAGS += \
    -Ithird_party/bearssl/inc -Ithird_party/bearssl/src -Ilibraries/libc/include -Ilibraries/libtls/compat \
    -DBR_AES_X86NI=0 -DBR_SSE2=0 -DBR_RDRAND=0
$(BUILD)/libraries/libc/text.c.o $(BUILD)/libraries/libc/vt.c.o \
$(BUILD)/kernel/drivers/video/vga_text.c.o: private CFLAGS += -Ilibraries/libc/include
FATFS := third_party/fatfs/ff.c third_party/fatfs/ffunicode.c
SRCS_C := $(sort kernel/main.c resources/font8x16.c libraries/libc/text.c libraries/libc/vt.c $(KERNEL_CRYPTO) $(FATFS) \
                  $(shell find kernel/core kernel/sched kernel/proc kernel/syscall \
                          kernel/fs kernel/gfx kernel/lib kernel/mm \
                          kernel/net kernel/tty -name '*.c') \
                  desktop/compositor/chrome.c desktop/compositor/theme.c desktop/session/login.c \
                  $(addprefix kernel/drivers/,$(ARCH_DRIVERS)) \
                  $(shell find kernel/arch/$(ARCH) -name '*.c'))
ifeq ($(E1000),builtin)
SRCS_C := $(filter-out kernel/core/module.c,$(SRCS_C))
endif
SRCS_S := $(sort $(shell find kernel/arch/$(ARCH) -name '*.S')) desktop/icons.S
OBJS   := $(patsubst %.c,$(BUILD)/%.c.o,$(SRCS_C)) \
          $(patsubst %.S,$(BUILD)/%.S.o,$(SRCS_S))
TEST_OBJS := $(filter-out $(BUILD)/kernel/main.c.o,$(OBJS)) \
             $(BUILD)/kernel/main-test.c.o $(BUILD)/tests/kernel/selftest.c.o \
             $(BUILD)/desktop/window_manager/tiles.c.o
DEPS   := $(sort $(OBJS:.o=.d) $(TEST_OBJS:.o=.d))
# Seed text stays available even when booting without an initrd.
ROOTFS_HEADER := $(BUILD)/generated/rootfs.h
$(ROOTFS_HEADER): tools/embed_rootfs.py rootfs/system/docs/README.txt rootfs/system/docs/help.txt rootfs/system/docs/motd.txt
	@mkdir -p $(dir $@)
	python3 $^ > $@

$(BUILD)/kernel/fs/vfs.c.o: $(ROOTFS_HEADER)
$(BUILD)/kernel/fs/vfs.c.o: CFLAGS += -I$(BUILD)/generated

# --- host unit tests --------------------------------------------------
HOST_CODECS := tests/host/legacy_audio libraries/libimage/decoders
HOST_SRCS   := $(sort $(wildcard kernel/fs/*.c) $(FATFS) system/shell/parse.c system/shell/regex.c \
                      kernel/proc/elf/loader.c kernel/mm/policy.c kernel/core/digest.c kernel/core/entropy.c \
                      $(wildcard $(addsuffix /*.c,$(HOST_CODECS))) \
                      kernel/lib/printf.c kernel/net/dns.c \
                      tests/host/dns.c tests/host/shim.c tests/host/test_main.c)
HOST_BIN    := $(BUILD)/tests/ciel-tests
# AddressSanitizer catches filesystem/parser memory bugs on the host, but the
# runtime is not installed everywhere, so probe for it.
HOST_SAN := $(shell echo 'int main(void){return 0;}' | \
              $(CC) -fsanitize=address,undefined -x c - -o /dev/null \
              >/dev/null 2>&1 && echo -fsanitize=address,undefined)
HOST_CFLAGS := -std=gnu11 -g -O1 -Wall -Wextra -Wno-unused-parameter \
               -DCIEL_HOST=1 $(KERNEL_INCLUDES) -Isystem/shell/include \
               $(addprefix -I,$(addsuffix /include,$(HOST_CODECS))) \
               -Itests/host -I$(BUILD)/generated $(HOST_SAN)
$(BUILD)/kernel/fs/catalog.c.o: CFLAGS += -DCIEL_TARGET='"$(ARCH)"'
$(BUILD)/kernel/core/digest.c.o: CFLAGS += -O2
$(BUILD)/desktop/window_manager/tiles.c.o: CFLAGS += -O2
HOST_CFLAGS += -DCIEL_TARGET='"$(ARCH)"'

.PHONY: all iso kernel resources run runhigh run-serial run-headless runvnc vncweb usb-image test check verify-reproducible clean distclean

RUN_ISO := $(if $(filter test,$(PROFILE)),$(TEST_ISO),$(ISO))
all: $(RUN_ISO) $(BUILD)/compile_commands.json

resources: $(BUILD)/desktop/icons.S.o

$(BUILD)/desktop/icons.S.o: resources/icons/atlas.bin

# --- kernel -----------------------------------------------------------
$(BUILD)/%.c.o: %.c Makefile
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/%.S.o: %.S Makefile
	@mkdir -p $(dir $@)
	$(CC) $(ASFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/kernel/main-test.c.o: kernel/main.c Makefile
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -DCIEL_TEST -MMD -MP -c $< -o $@

$(KERNEL): $(OBJS)
$(TEST_KERNEL): $(TEST_OBJS)
$(KERNEL) $(TEST_KERNEL): kernel/arch/$(ARCH)/linker.ld Makefile
	@mkdir -p $(dir $@)
	$(LD) $(LDFLAGS) -Map=$(@:.elf=.map) -o $@ $(filter %.o,$^) $(LIBGCC)
	@echo "  kernel: $$(stat -c%s $@) bytes"

kernel: $(KERNEL)

# --- isolated userspace and initrd -----------------------------------
include sdk/programs.mk

WIFI_SRC := $(addprefix kernel/drivers/net/rtl8821ce/,pci.c radio.c station.c security.c legacy.c) \
    $(addprefix third_party/bearssl/src/,hash/sha1.c mac/hmac.c codec/dec32be.c codec/enc32be.c \
    hash/md5.c codec/dec32le.c codec/enc32le.c \
    symcipher/aes_ct.c symcipher/aes_ct_enc.c symcipher/aes_ct_dec.c symcipher/aes_ct_ctrcbc.c \
    symcipher/aes_ct_cbcdec.c aead/ccm.c)
ifeq ($(E1000),module)
DRIVERS := $(STAGE)/system/drivers
NET_MODULES := $(addprefix $(DRIVERS)/network/,$(addsuffix .ko,$(NET_DRIVERS) e1000e))
PCM_MODULES := $(addprefix $(DRIVERS)/audio/,$(addsuffix .ko,$(PCM_DRIVERS)))
VIDEO_MODULES := $(addprefix $(DRIVERS)/video/,$(addsuffix .ko,$(subst _,-,$(VIDEO_DRIVERS))))
INPUT_MODULES := $(DRIVERS)/input/synaptics.ko $(DRIVERS)/input/alps.ko
DRIVER_INDEX := $(STAGE)/system/registry/drivers.idx
MODULE_FLAGS := -g0 -Os -fno-function-sections -fno-data-sections -DCIEL_MODULE -MMD -MP
$(DRIVERS)/video/virtio-gpu.ko: kernel/drivers/video/virtio_gpu.c
$(DRIVERS)/video/svga.ko: kernel/drivers/video/svga.c
$(DRIVERS)/video/vbva.ko: kernel/drivers/video/vbva.c
$(DRIVERS)/video/rage128.ko $(DRIVERS)/video/radeon.ko: kernel/drivers/video/ati.c
$(DRIVERS)/video/radeon.ko: private CFLAGS += -DCIEL_RADEON
$(DRIVERS)/input/synaptics.ko: kernel/drivers/input/synaptics.c
$(DRIVERS)/input/alps.ko: kernel/drivers/input/alps.c
$(VIDEO_MODULES) $(INPUT_MODULES): Makefile
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(MODULE_FLAGS) -c $(filter %.c,$^) -o $@
$(DRIVERS)/audio/%.ko: kernel/drivers/audio/%.c Makefile
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(MODULE_FLAGS) -c $< -o $@
$(DRIVERS)/network/%.ko: kernel/drivers/net/%.c Makefile
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(MODULE_FLAGS) -c $< -o $@
$(DRIVERS)/network/e1000e.ko: kernel/drivers/net/e1000.c Makefile
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(MODULE_FLAGS) -DCIEL_E1000E -c $< -o $@
-include $(NET_MODULES:.ko=.d) $(PCM_MODULES:.ko=.d) $(VIDEO_MODULES:.ko=.d) $(INPUT_MODULES:.ko=.d)
WIFI_MODULE := $(STAGE)/system/drivers/network/rtl8821ce.ko
WIFI_FW := $(STAGE)/system/firmware/rtw8821c_fw.bin
WIFI_LICENSES := $(addprefix $(STAGE)/system/docs/rtl8821ce/,firmware.txt rtw88.txt)
WIFI_OBJ := $(patsubst %.c,$(BUILD)/wifi/%.o,$(WIFI_SRC))
$(BUILD)/wifi/%.o: %.c Makefile
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -g0 -Os -fno-function-sections -fno-data-sections -Ithird_party \
	    -Ikernel/drivers/net/rtl8821ce -Ithird_party/bearssl/inc -Ithird_party/bearssl/src -Ilibraries/libc/include \
	    -Ilibraries/libtls/compat -DBR_AES_X86NI=0 -DBR_SSE2=0 -DBR_RDRAND=0 -MMD -MP -c $< -o $@
-include $(WIFI_OBJ:.o=.d)
WIFI_RADIO_TEST := $(BUILD)/tests/wifi-radio.ko
-include $(BUILD)/wifi/tests/qemu/wifi_radio.d
$(WIFI_RADIO_TEST): $(BUILD)/wifi/tests/qemu/wifi_radio.o $(filter-out %/pci.o %/radio.o,$(WIFI_OBJ))
	@mkdir -p $(@D)
	$(LD) -m elf_i386 -r -x -o $@ $^
$(WIFI_MODULE): $(WIFI_OBJ)
	@mkdir -p $(@D)
	$(LD) -m elf_i386 -r -x -o $@ $^
$(WIFI_FW): third_party/rtl8821ce/rtw8821c_fw.bin
	@mkdir -p $(@D)
	cp $< $@
$(WIFI_LICENSES): $(STAGE)/system/docs/rtl8821ce/%: third_party/rtl8821ce/%
	@mkdir -p $(@D)
	cp $< $@
POWER := $(DRIVERS)/power
POWER_MODULES := $(addprefix $(POWER)/,acpi.ko battery.ko acpi-lid.ko acpi-video.ko acpi-thermal.ko apm.ko)
BATTERY_LICENSE := $(STAGE)/system/docs/uacpi.txt
BATTERY_SRC := $(sort $(addprefix kernel/drivers/power/,acpi.c ec.c host.c) $(wildcard third_party/uacpi/source/*.c))
BATTERY_OBJ := $(patsubst %.c,$(BUILD)/battery/%.o,$(BATTERY_SRC))
$(BUILD)/battery/%.o: %.c Makefile
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -g0 -Os -Ithird_party/uacpi/include -DUACPI_REDUCED_HARDWARE \
	    -DUACPI_DEFAULT_LOOP_TIMEOUT_SECONDS=1 -DUACPI_DEFAULT_MAX_CALL_STACK_DEPTH=32 \
	    -DUACPI_DEFAULT_LOG_LEVEL=UACPI_LOG_ERROR -MMD -MP -c $< -o $@
POWER_CLIENTS := $(filter-out $(POWER)/acpi.ko,$(POWER_MODULES))
$(BUILD)/battery/kernel/drivers/power/apm.o: CFLAGS += -DCIEL_MODULE
-include $(BATTERY_OBJ:.o=.d) $(patsubst $(POWER)/%.ko,$(BUILD)/battery/kernel/drivers/power/%.d,$(POWER_CLIENTS))
$(POWER)/acpi.ko: $(BATTERY_OBJ)
$(POWER_CLIENTS): $(POWER)/%.ko: $(BUILD)/battery/kernel/drivers/power/%.o
$(POWER_MODULES): kernel/drivers/power/module.ld
	@mkdir -p $(@D)
	$(LD) -m elf_i386 -r -x --gc-sections -u ciel_module -T kernel/drivers/power/module.ld \
	    -o $@ $(filter %.o,$^) $(LIBGCC)
$(BATTERY_LICENSE): third_party/uacpi/LICENSE
	@mkdir -p $(@D)
	cp $< $@
$(DRIVER_INDEX): $(NET_MODULES) $(PCM_MODULES) $(VIDEO_MODULES) $(INPUT_MODULES) $(WIFI_MODULE) $(POWER_MODULES) tools/drivers.py
	@mkdir -p $(@D)
	python3 tools/drivers.py $@ 8086:100e,8086:100f,8086:100c,8086:101e@03=$(DRIVERS)/network/e1000.ko \
	    8086:10d3,8086:109a@00=$(DRIVERS)/network/e1000e.ko \
	    8086:1229,8086:1209=$(DRIVERS)/network/e100.ko \
	    10b7:9000,10b7:9050,10b7:9055,10b7:9200@78=$(DRIVERS)/network/3c59x.ko \
	    1106:3065@40,1106:3106@95=$(DRIVERS)/network/rhine.ko \
	    14e4:170c@02=$(DRIVERS)/network/b44.ko \
	    10de:00df@a2,10de:0057@a3=$(DRIVERS)/network/nforce-net.ko \
	    usb:network=$(DRIVERS)/network/cdc-ether.ko \
	    usb:network=$(DRIVERS)/network/asix.ko \
	    usb:network=$(DRIVERS)/network/rtl8152.ko \
	    1022:2000=$(DRIVERS)/network/pcnet.ko \
	    10ec:8139,10ec:8168,10ec:8169=$(DRIVERS)/network/realtek.ko \
	    8086:2415,8086:2425,8086:2445,8086:2485,8086:24c5,8086:24d5,8086:266e=$(DRIVERS)/audio/ac97-intel.ko \
	    1106:3058,1106:3059@30,1106:3059@50,1106:3059@60=$(DRIVERS)/audio/ac97-via.ko \
	    1274:5000,1274:1371=$(DRIVERS)/audio/es137x.ko \
	    isa:sb16=$(DRIVERS)/audio/sb16.ko \
	    usb:audio=$(DRIVERS)/audio/usb-audio.ko \
	    ps2:synaptics=$(DRIVERS)/input/synaptics.ko \
	    ps2:alps=$(DRIVERS)/input/alps.ko \
	    1af4:1050=$(DRIVERS)/video/virtio-gpu.ko 15ad:0405,80ee:beef=$(DRIVERS)/video/svga.ko \
	    80ee:beef=$(DRIVERS)/video/vbva.ko \
	    1002:5046@00=$(DRIVERS)/video/rage128.ko 1002:5159@00=$(DRIVERS)/video/radeon.ko \
	    class:040300,15ad:1977,1002:4383,1002:437b,1022:780d=$(DRIVERS)/audio/hda.ko \
	    10ec:c821=$(WIFI_MODULE) apm:bios=$(POWER)/apm.ko acpi:power=$(POWER)/acpi.ko \
	    acpi:battery=$(POWER)/battery.ko,power/acpi.ko \
	    acpi:lid=$(POWER)/acpi-lid.ko,power/acpi.ko \
	    acpi:video=$(POWER)/acpi-video.ko,power/acpi.ko \
	    acpi:thermal=$(POWER)/acpi-thermal.ko,power/acpi.ko
endif

$(BUILD)/generated/runtime.h: Makefile libraries/libraries.mk sdk/programs.mk
	@mkdir -p $(@D)
	printf '"%s",\n' $(sort libdl libui libgfx libfont $(addprefix lib,$(PUBLIC))) > $@
$(BUILD)/kernel/proc/elf/cache.c.o: $(BUILD)/generated/runtime.h
$(BUILD)/kernel/proc/elf/cache.c.o: CFLAGS += -I$(BUILD)/generated

MEMBERS := $(BUILD)/live.list
TEST_MEMBERS := $(BUILD)/test.list
DOCS := $(patsubst rootfs/%,$(STAGE)/%,$(wildcard rootfs/system/docs/*.txt))
$(DOCS): $(STAGE)/%: rootfs/%
	@mkdir -p $(@D)
	sed 's|@HOME@|/users/sammy|g' $< > $@
SAMPLES := $(STAGE)/apps/document_viewer.app/assets/coast.pdf \
           $(STAGE)/apps/image_viewer.app/assets/demo.bmp \
           $(STAGE)/apps/media_player.app/assets/demo.wav
$(STAGE)/apps/document_viewer.app/assets/coast.pdf: tools/gen_sample_pdf.py
$(STAGE)/apps/image_viewer.app/assets/demo.bmp: tools/gen_sample_bmp.py
$(STAGE)/apps/media_player.app/assets/demo.wav: tools/gen_sample_wav.py
$(SAMPLES):
	@mkdir -p $(@D)
	python3 $< $@

# Explicit members keep stale build products out of the boot image.
LIVE_FILES := $(UTIL_ELFS) $(APP_ELFS) $(MANIFESTS) $(MEDIA_LIBS) $(DOCS) $(REGISTRY)
LIVE_FILES += $(WIN_LIBS)
ifeq ($(filter desktop minimal,$(PROFILE)),)
LIVE_FILES += $(ARCADE_FILES)
endif
RUNNERS := $(patsubst apps/%/runner,$(STAGE)/system/registry/runners/%,$(wildcard apps/*/runner))
RUNNERS := $(filter $(patsubst $(STAGE)/apps/%.app/manifest,$(STAGE)/system/registry/runners/%,$(MANIFESTS)),$(RUNNERS))
$(RUNNERS): $(STAGE)/system/registry/runners/%: apps/%/runner
	@mkdir -p $(@D)
	cp $< $@
LIVE_FILES += $(RUNNERS)

# Local repositories require an explicit override when building an image.
PKG_CONFIG ?= rootfs/system/registry/pkg.conf
SERVICES_CONFIG ?= $(if $(filter minimal,$(PROFILE)),rootfs/system/registry/services-minimal.conf,rootfs/system/registry/services.conf)
.PHONY: pkg-config services-config
$(STAGE)/system/registry/pkg.conf: pkg-config $(PKG_CONFIG)
	@mkdir -p $(@D)
	@cmp -s "$(PKG_CONFIG)" "$@" || cp "$(PKG_CONFIG)" "$@"
$(STAGE)/system/registry/services.conf: services-config $(SERVICES_CONFIG)
	@mkdir -p $(@D)
	@cmp -s "$(SERVICES_CONFIG)" "$@" || cp "$(SERVICES_CONFIG)" "$@"
LIVE_FILES += $(STAGE)/system/registry/pkg.conf $(STAGE)/system/registry/services.conf
LIVE_FILES += $(STAGE)/apps/brush.app/assets/icon.bmp $(STAGE)/apps/brush.app/assets/tools.argb
$(SURFTABLE_APP)/assets/%: $(SURFTABLE_DIR)/% $(SURFTABLE_SOURCE)
	@mkdir -p $(@D)
	cp $< $@
LIVE_FILES += $(addprefix $(SURFTABLE_APP)/assets/,home.html help.html portal.css surftable.png badge.png)
$(STAGE)/system/fonts/reader.bin: apps/surftable/reader.bin
	@mkdir -p $(@D)
	cp $< $@
$(STAGE)/system/fonts/%: resources/fonts/%
	@mkdir -p $(@D)
	cp $< $@
SYSTEM_FONTS := LiberationSans-Regular.ttf LiberationMono-Regular.ttf LiberationSerif-Regular.ttf ciel-8x16.psf OFL.txt
LIVE_FILES += $(STAGE)/system/fonts/reader.bin $(addprefix $(STAGE)/system/fonts/,$(SYSTEM_FONTS))
$(STAGE)/system/certs/mozilla-roots.pem: libraries/libtls/cacert.pem
	@mkdir -p $(@D)
	cp $< $@
LIVE_FILES += $(STAGE)/system/certs/mozilla-roots.pem
LIVE_FILES += $(STAGE)/apps/document_viewer.app/assets/icon.bmp $(CUSTOM_APP_ICONS)
ifeq ($(DESKTOP),0)
LIVE_FILES := $(filter-out $(STAGE)/apps/% $(STAGE)/system/fonts/% $(STAGE)/system/certs/% $(MEDIA_LIBS) $(REGISTRY),$(LIVE_FILES)) $(APP_ELFS) $(MANIFESTS)
LIVE_FILES += $(SHARED)/libc.so.1 $(SHARED)/libciel.so.1
ifeq ($(WINRUN),1)
LIVE_FILES += $(SHARED)/libdeflate.so.1
endif
SAMPLES :=
else ifeq ($(PROFILE),desktop)
LIVE_FILES := $(filter-out $(STAGE)/apps/surftable.app/%,$(LIVE_FILES))
endif
ifneq ($(PROFILE),minimal)
$(STAGE)/apps/media_player.app/assets/cover.jpg: apps/media_player/cover.jpg
	@mkdir -p $(@D)
	cp $< $@
$(TEST_MEMBERS): $(STAGE)/apps/media_player.app/assets/cover.jpg
endif
LIVE_FILES += $(NET_MODULES) $(PCM_MODULES) $(VIDEO_MODULES) $(INPUT_MODULES) $(WIFI_MODULE) $(WIFI_FW) $(WIFI_LICENSES) $(POWER_MODULES) $(BATTERY_LICENSE) $(DRIVER_INDEX)
PE32_FIXTURES := $(addprefix $(TEST_STAGE)/,hello.exe crt.exe fixed.exe missing.exe dialog.exe exports.exe sample.dll)
$(PE32_FIXTURES): tools/gen_sample_pe32.py
	@mkdir -p $(@D)
	python3 $< $@
ifeq ($(WINRUN),1)
$(TEST_MEMBERS): $(PE32_FIXTURES)
include tests/win32/samples.mk
endif
$(TEST_MEMBERS): $(EXAMPLE_ELFS) $(PROBE_ELFS) $(PROBE_LIBS) $(SDK_PROBES) $(MEDIA_FIXTURES) $(SAMPLES)
$(MEMBERS) $(TEST_MEMBERS): $(LIVE_FILES) Makefile $(USER_RULES) apps $(wildcard apps/*/)
	printf '%s\n' $(sort $(patsubst $(STAGE)/%,%,$(filter $(STAGE)/%,$^))) > $@

# --- BIOS El Torito ISO ------------------------------------------------
BOOT ?= normal
BOOT_TIMEOUT ?= 3
BOOT_OPTIONS := --boot "$(BOOT)" --timeout "$(BOOT_TIMEOUT)"
.PHONY: boot-options
$(BUILD)/boot.options: boot-options
	@mkdir -p $(@D)
	@printf '%s\n' "$(BOOT)" "$(BOOT_TIMEOUT)" > $@.tmp
	@cmp -s $@.tmp $@ || mv $@.tmp $@
.PHONY: data-iso root-iso installed-iso storage-test uefi-test live-memory
uefi-test: $(ISO) $(TEST_ISO)
	python3 tests/qemu/uefi_test.py $(BUILD)
live-memory: $(TEST_ISO)
	python3 tests/qemu/live_memory.py $(BUILD)
data-iso root-iso installed-iso: $(KERNEL) $(MEMBERS)
	python3 boot/bios/build_image.py $^ boot/bios/loader.asm $(BUILD)/$@.img \
	    --iso $(BUILD)/ciel-$(subst -iso,,$@).iso $(BOOT_OPTIONS) \
	    $(if $(filter installed-iso,$@),--installed) \
	    $(if $(filter data-iso installed-iso,$@),--data-uuid "$(DATA_UUID)",--root "$(ROOT)")
$(ISO): $(KERNEL) $(MEMBERS)
$(TEST_ISO): $(TEST_KERNEL) $(TEST_MEMBERS)
UEFI_CC ?= clang --target=x86_64-windows-gnu
$(BUILD)/BOOTX64.EFI: boot/uefi/loader.c boot/uefi/entry.asm boot/common/include/ciel/boot_info.h Makefile
	@mkdir -p $(@D)
	$(UEFI_CC) -std=c11 -Os -ffreestanding -fno-stack-protector -mno-red-zone -fshort-wchar \
	    -Wall -Wextra -Werror -DCIEL_HOST -Ikernel/include -Iboot/common/include -Isdk/include -c $< -o $@.obj
	nasm -f win64 boot/uefi/entry.asm -o $@.entry
	ld -mi386pep --subsystem 10 --entry efi_main --image-base 0x400000 --no-insert-timestamp \
	    -s -o $@ $@.obj $@.entry

$(ISO) $(TEST_ISO): boot/bios/loader.asm boot/bios/mbr.asm boot/bios/build_image.py boot/uefi/esp.py $(BUILD)/BOOTX64.EFI Makefile $(BUILD)/boot.options
	python3 boot/bios/build_image.py $(filter %.elf %.list,$^) boot/bios/loader.asm $(@:.iso=-boot.img) --iso $@ --efi $(BUILD)/BOOTX64.EFI $(BOOT_OPTIONS)
	@echo "  image : $@ ($$(stat -c%s $@) bytes)"

iso: $(RUN_ISO)

# --- editor support ---------------------------------------------------
$(BUILD)/compile_commands.json: tools/compile_commands.py Makefile $(USER_RULES) \
                               kernel/arch/$(ARCH)/drivers.mk $(SRCS_C) $(HOST_SRCS) \
                               | $(RUN_ISO)
	python3 $< $(MAKE_COMMAND) ARCH=$(ARCH) PROFILE=$(PROFILE) WINRUN=$(WINRUN) BUILD=$(BUILD) CC="$(CC)" kernel programs $(HOST_BIN) > $@.tmp
	mv $@.tmp $@

# --- running ----------------------------------------------------------
run runhigh run-serial run-headless runvnc vncweb: export ISO := $(RUN_ISO)
# Keep Live sessions disposable, but back the home directory with a private
# EXT2 image when e2fsprogs is available. Never select a host disk by probing.
DATA ?= auto
RUNNER = python3 tools/run_profile.py $(if $(filter test,$(PROFILE)),$(TEST_KERNEL) $(TEST_MEMBERS),$(KERNEL) $(MEMBERS)) $(BOOT_OPTIONS) --data "$(DATA)"
run: $(RUN_ISO)
	$(RUNNER)

runhigh: $(RUN_ISO)
	$(RUNNER) --high

run-serial: $(RUN_ISO)
	$(RUNNER) --serial-stdio

run-headless: $(RUN_ISO)
	$(RUNNER) --headless

# Serve the display over VNC instead of opening a local window (VNC := address)
runvnc: $(RUN_ISO)
	$(RUNNER) --vnc

# Serve password-protected VNC over HTTP/WebSocket on all interfaces (default :6080)
vncweb: $(RUN_ISO)
	python3 tools/vncweb.py

usb-image:
	tools/make_usb_image.sh

# --- tests ------------------------------------------------------------
HOST_HEADERS := $(wildcard third_party/fatfs/*.h kernel/include/ciel/*.h kernel/include/ciel/*/*.h \
                kernel/arch/$(ARCH)/include/arch/*.h kernel/fs/*.h kernel/proc/elf/*.h \
                system/shell/include/ciel/*.h tests/host/ciel/*.h tests/host/*.h \
                sdk/include/uapi/ciel/*.h $(addsuffix /include/ciel/*.h,$(HOST_CODECS))) \
                kernel/drivers/net/rtl_ring.h kernel/drivers/net/pci_dma.h kernel/drivers/video/svga_fifo.h kernel/drivers/block/ata.h
HOST_GFX := kernel/gfx/rect.c desktop/window_manager/tiles.c libraries/libc/vt.c
$(HOST_BIN): $(HOST_SRCS) $(HOST_GFX) desktop/window_manager/tiles.h libraries/libc/include/ciel/vt.h $(ROOTFS_HEADER) $(HOST_HEADERS) Makefile
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) $(HOST_SRCS) $(HOST_GFX) -o $@

WIFI_TEST := $(BUILD)/tests/wifi
XL_TEST := $(BUILD)/tests/3com
PCI_NET_TESTS := $(addprefix $(BUILD)/tests/,e100 pcnet realtek)
$(BUILD)/tests/e100: private HOST_CFLAGS += -DTEST_E100
$(BUILD)/tests/pcnet: private HOST_CFLAGS += -DTEST_PCNET
$(PCI_NET_TESTS): $(BUILD)/tests/%: tests/host/net-pci.c kernel/drivers/net/%.c $(HOST_HEADERS) Makefile
	@mkdir -p $(@D)
	$(CC) $(HOST_CFLAGS) $< -o $@
MMIO_NET_TESTS := $(BUILD)/tests/b44 $(BUILD)/tests/nforce-net
E1000_TESTS := $(BUILD)/tests/e1000 $(BUILD)/tests/e1000e
$(BUILD)/tests/e1000e: private HOST_CFLAGS += -DCIEL_E1000E
$(E1000_TESTS): tests/host/e1000.c kernel/drivers/net/e1000.c kernel/drivers/net/e1000.h $(HOST_HEADERS) Makefile
	@mkdir -p $(@D)
	$(CC) $(HOST_CFLAGS) $< -o $@
ATI_TESTS := $(BUILD)/tests/rage128 $(BUILD)/tests/radeon
$(BUILD)/tests/radeon: private HOST_CFLAGS += -DCIEL_RADEON
$(ATI_TESTS): tests/host/ati.c kernel/drivers/video/ati.c $(HOST_HEADERS) Makefile
	@mkdir -p $(@D)
	$(CC) $(HOST_CFLAGS) $< -o $@
$(MMIO_NET_TESTS): $(BUILD)/tests/%: tests/host/%.c kernel/drivers/net/%.c $(HOST_HEADERS) Makefile
	@mkdir -p $(@D)
	$(CC) $(HOST_CFLAGS) $< -o $@
RHINE_TEST := $(BUILD)/tests/rhine
PAD_TEST := $(BUILD)/tests/synaptics $(BUILD)/tests/alps
PCM_TESTS := $(addprefix $(BUILD)/tests/,ac97-via es137x hda usb-audio)
$(BUILD)/tests/usb-audio: kernel/drivers/usb/host.h
SATA_TEST := $(BUILD)/tests/sata-pio
USB_NET_TESTS := $(addprefix $(BUILD)/tests/,cdc-ether asix rtl8152)
APM_TEST := $(BUILD)/tests/apm
ISA_TEST := $(BUILD)/tests/isa
$(ISA_TEST): tests/host/isa.c kernel/drivers/bus/isa.c boot/common/include/ciel/boot_info.h $(HOST_HEADERS) Makefile
	@mkdir -p $(@D)
	$(CC) $(HOST_CFLAGS) $< -o $@
$(APM_TEST): tests/host/apm.c kernel/drivers/power/apm.c $(HOST_HEADERS) Makefile
	@mkdir -p $(@D)
	$(CC) $(HOST_CFLAGS) $< -o $@
$(USB_NET_TESTS): $(BUILD)/tests/%: tests/host/%.c kernel/drivers/net/%.c kernel/drivers/usb/host.h $(HOST_HEADERS) Makefile
	@mkdir -p $(@D)
	$(CC) $(HOST_CFLAGS) $< -o $@
$(SATA_TEST): tests/host/sata-pio.c kernel/drivers/block/ata.c $(HOST_HEADERS) Makefile
	@mkdir -p $(@D)
	$(CC) $(HOST_CFLAGS) $< -o $@
$(PCM_TESTS): $(BUILD)/tests/%: tests/host/%.c kernel/drivers/audio/%.c kernel/drivers/audio/ac97.h $(HOST_HEADERS) Makefile
	@mkdir -p $(@D)
	$(CC) $(HOST_CFLAGS) $< -o $@
$(BUILD)/tests/alps: kernel/drivers/input/alps.h
$(PAD_TEST): $(BUILD)/tests/%: tests/host/%.c kernel/drivers/input/%.c kernel/drivers/input/trackpoint.h $(HOST_HEADERS) Makefile
	@mkdir -p $(@D)
	$(CC) $(HOST_CFLAGS) $< -o $@
$(RHINE_TEST): tests/host/rhine.c kernel/drivers/net/rhine.c $(HOST_HEADERS) Makefile
	@mkdir -p $(@D)
	$(CC) $(HOST_CFLAGS) $< -o $@
$(XL_TEST): tests/host/3com/model.c kernel/drivers/net/3c59x.c $(HOST_HEADERS) Makefile
	@mkdir -p $(@D)
	$(CC) $(HOST_CFLAGS) $< -o $@
$(WIFI_TEST): tests/host/wifi/driver.c kernel/core/digest.c $(filter-out %/pci.c %/radio.c,$(WIFI_SRC)) \
              $(wildcard kernel/drivers/net/rtl8821ce/*.[ch]) $(HOST_HEADERS) Makefile
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -Ithird_party/bearssl/inc -Ithird_party/bearssl/src \
	    -Ikernel/drivers/net/rtl8821ce -ffunction-sections -fdata-sections -Wl,--gc-sections \
	    $(filter-out %/pci.c %/radio.c,$(filter %.c,$^)) -o $@

$(BUILD)/tests/pe32: tests/host/pe32.c libraries/libpe32/pe32.c libraries/libpe32/include/pe32.h
	@mkdir -p $(@D)
	$(CC) -std=gnu11 -Wall -Wextra -Werror -O1 $(HOST_SAN) -Ilibraries/libpe32/include $(filter %.c,$^) -o $@
.PHONY: pe32-test
pe32-test: $(BUILD)/tests/pe32 $(addprefix $(TEST_STAGE)/,hello.exe fixed.exe sample.dll)
	@$^
test: pe32-test

MIDI_TEST := $(BUILD)/tests/midi
$(MIDI_TEST): tests/host/arcade/music.c libraries/libmidi/midi.c libraries/libmidi/bank.c libraries/libmidi/internal.h libraries/libmidi/include/midi.h
	@mkdir -p $(@D)
	$(CC) -std=c11 -Wall -Wextra -Werror -O1 $(HOST_SAN) -Ilibraries/libmidi/include $(filter %.c,$^) -o $@

GAME_TESTS := $(addprefix $(BUILD)/tests/game-,$(GAMES))
$(GAME_TESTS): $(BUILD)/tests/game-%: tests/host/arcade/play.c apps/%/main.c apps/arcade/arcade.h
	@mkdir -p $(@D)
	$(CC) -std=c11 -Wall -Wextra -Werror -O1 $(HOST_SAN) -DTEST_$* -Iapps -Iapps/arcade \
		-Isdk/include/uapi -Ilibraries/libui/include -Ilibraries/libgfx/include -Ilibraries/libfont/include \
		-Ilibraries/libciel/include -idirafter libraries/libc/include -ffunction-sections -Wl,--gc-sections $< -o $@

GAMENG_SRCS := $(addprefix libraries/libgameng/,engine.c gfx.c audio.c cards.c)
GAMENG_HDRS := $(wildcard libraries/libgameng/*.h libraries/libgameng/include/*.h libraries/libgameng/include/gameng/*.h)
GAMENG_HOST_FLAGS := -std=c11 -Wall -Wextra -Werror -O1 $(HOST_SAN) -DGAMENG_HOST \
	-Ilibraries/libgameng/include -Isdk/include/uapi -Ilibraries/libui/include \
	-Ilibraries/libgfx/include -Ilibraries/libfont/include -Ilibraries/libciel/include \
	-idirafter libraries/libc/include -ffunction-sections -fdata-sections -Wl,--gc-sections

GAMENG_TEST := $(BUILD)/tests/gameng
$(GAMENG_TEST): tests/host/gameng.c $(GAMENG_SRCS) $(GAMENG_HDRS)
	@mkdir -p $(@D)
	$(CC) $(GAMENG_HOST_FLAGS) $< $(GAMENG_SRCS) -o $@

BOARD_GAME_TESTS := $(addprefix $(BUILD)/tests/board-,$(BOARD_GAMES))
$(BOARD_GAME_TESTS): $(BUILD)/tests/board-%: tests/host/games/board.c apps/%/main.c $(GAMENG_SRCS) $(GAMENG_HDRS)
	@mkdir -p $(@D)
	$(CC) $(GAMENG_HOST_FLAGS) -DGAMENG_TEST_NO_MAIN -DTEST_$* -Iapps $< $(GAMENG_SRCS) -o $@

$(BUILD)/tests/vmware-display: tests/host/vmware-display.c kernel/drivers/video/vmware.c kernel/drivers/video/vmware.h $(HOST_HEADERS) Makefile
	@mkdir -p $(@D)
	$(CC) $(HOST_CFLAGS) $< -o $@

test: $(HOST_BIN) $(XL_TEST) $(MMIO_NET_TESTS) $(E1000_TESTS) $(PCI_NET_TESTS) $(ATI_TESTS) $(RHINE_TEST) $(PAD_TEST) $(PCM_TESTS) $(SATA_TEST) $(USB_NET_TESTS) $(APM_TEST) $(ISA_TEST) $(WIFI_TEST) $(MIDI_TEST) $(GAME_TESTS) $(GAMENG_TEST) $(BOARD_GAME_TESTS) $(SKY_BANK) $(filter %.mid,$(ARCADE_FILES)) $(BUILD)/tests/vmware-display
	@$(HOST_BIN)
	@$(BUILD)/tests/vmware-display
	@$(XL_TEST)
	@for test in $(MMIO_NET_TESTS) $(E1000_TESTS) $(PCI_NET_TESTS); do $$test || exit 1; done
	@for test in $(ATI_TESTS); do $$test || exit 1; done
	@$(RHINE_TEST)
	@for test in $(PAD_TEST); do $$test || exit 1; done
	@for test in $(PCM_TESTS); do $$test || exit 1; done
	@$(SATA_TEST)
	@for test in $(USB_NET_TESTS); do $$test || exit 1; done
	@$(APM_TEST)
	@$(ISA_TEST)
	@$(WIFI_TEST)
	@$(MIDI_TEST) $(SKY_BANK) $(filter %.mid,$(ARCADE_FILES))
	@for test in $(GAME_TESTS); do $$test || exit 1; done
	@$(GAMENG_TEST)
	@for test in $(BOARD_GAME_TESTS); do $$test || exit 1; done
	@python3 tests/host/driver_index_test.py
	@python3 tests/host/deflate_test.py
	@python3 tests/host/archive_test.py
	@python3 tests/host/reader_test.py
	@python3 tests/host/image_codec_test.py
	@python3 tests/host/brush_test.py
	@python3 tests/host/font_test.py
	@python3 tests/host/ini_test.py
	@python3 tests/host/json_test.py
	@python3 tests/host/xml_test.py
	@python3 tests/host/web_test.py

$(BUILD)/tests/disk: tests/disk.c $(filter-out tests/host/test_main.c kernel/core/entropy.c,$(HOST_SRCS)) \
                     $(ROOTFS_HEADER) $(HOST_HEADERS) Makefile
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) $(filter %.c,$^) -o $@

storage-test: $(BUILD)/tests/disk $(TEST_ISO) $(ISO)
	python3 tests/disks.py $<
	python3 tests/qemu/journal_test.py $(BUILD)
	python3 tests/qemu/storage_test.py --iso $(TEST_ISO) --production $(ISO)
	python3 tests/qemu/preferences_test.py $(BUILD)
	python3 tests/qemu/desktop_links_test.py $(BUILD)
	python3 tests/qemu/diskman_test.py $(BUILD)
	python3 tests/qemu/installer_test.py $(BUILD)
	python3 tests/qemu/music_library_test.py $(BUILD)
	python3 tests/qemu/usb_test.py $(TEST_ISO)

.PHONY: check-image
check-image: $(ISO)
	python3 tests/qemu/isolation_image_test.py --kernel $(KERNEL) --iso $(ISO) --members $(MEMBERS) --profile $(PROFILE) --winrun $(WINRUN)

check: test check-image $(TEST_ISO) $(WIFI_RADIO_TEST)
	python3 tests/qemu/bootloader_test.py --iso $(ISO) --test-iso $(TEST_ISO) --test-kernel $(TEST_KERNEL)
	$(if $(VIDEO_MODULES),python3 tests/qemu/ati_test.py $(ISO) $(KERNEL))
	python3 tests/qemu/pc_test.py $(TEST_ISO)
	$(if $(PCM_MODULES),python3 tests/qemu/usb_audio_test.py $(TEST_ISO))
	$(if $(NET_MODULES),python3 tests/qemu/ethernet_test.py $(TEST_ISO))
	$(if $(NET_MODULES),python3 tests/qemu/usb_ethernet_test.py $(TEST_ISO))
	$(if $(POWER_MODULES),python3 tests/qemu/battery_test.py $(ISO))
	$(if $(POWER_MODULES),python3 tests/qemu/apm_test.py $(ISO))
	python3 tests/qemu/network_test.py $(TEST_ISO)
	$(if $(WIFI_RADIO_TEST),python3 tests/qemu/wifi_test.py $(BUILD))
	python3 tests/qemu/surftable_test.py $(ISO)
	python3 tests/qemu/socket_test.py $(TEST_ISO)
	python3 tests/qemu/crypto_test.py $(TEST_ISO)
	python3 tests/qemu/tpm_test.py $(TEST_ISO)
	python3 tests/qemu/https_test.py $(TEST_ISO)
	python3 tests/qemu/live_test.py $(BUILD)
	python3 tests/qemu/qemu_test.py --iso $(TEST_ISO) --mem 8 --probes
	python3 tests/qemu/drop_test.py $(TEST_ISO)
	python3 tests/qemu/tray_test.py $(TEST_ISO)
	python3 tests/qemu/brush_test.py $(TEST_ISO)
	python3 tests/qemu/reader_test.py $(TEST_ISO)
	python3 tests/qemu/games_test.py $(ISO)
	python3 tests/qemu/editor_recovery_test.py $(TEST_ISO)
	python3 tests/qemu/session_test.py $(BUILD)
	python3 tests/qemu/accounts_test.py $(BUILD)
	python3 tests/qemu/user_process_test.py --iso $(TEST_ISO)
	python3 tests/qemu/process_preemption_test.py --iso $(TEST_ISO) --mem 64 --cpus 2
	python3 tests/qemu/user_spawn_test.py --iso $(TEST_ISO) --mem 8
	python3 tests/qemu/dynamic_link_test.py --iso $(TEST_ISO) --mem 8
	$(if $(WIN_LIBS),python3 tests/qemu/pe32_test.py --iso $(TEST_ISO) --mem 8)
	python3 tests/qemu/artwork_test.py $(TEST_ISO)
	python3 tests/qemu/dynamic_invalid_test.py --kernel $(TEST_KERNEL) \
		--members $(TEST_MEMBERS) --loader boot/bios/loader.asm

# Build the kernel and ISO twice from a clean tree and compare the results.
verify-reproducible:
	+@python3 tools/verify_reproducible.py "$(MAKE)" "$(BUILD)" "$(NAME)" "$(DEBUG_HEADERS)"

clean:
	rm -rf $(BUILD)

distclean: clean

-include $(DEPS)
