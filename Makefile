# =====================================================================
#  Ciel - top level build
#
#  make            build the kernel and the bootable ISO image
#  make run        build and launch Ciel in QEMU (graphical window)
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
KERNEL    := $(BUILD)/$(NAME).elf
ISO       := $(BUILD)/$(NAME).iso
MAP       := $(BUILD)/$(NAME).map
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

# --- toolchain --------------------------------------------------------
CC        := gcc
LD        := ld
OBJCOPY   := objcopy

INCLUDES := -Ikernel/include -Isdk/include -Iboot/common/include -Isystem/shell/include -Idesktop/include

# Freestanding 32-bit code: no libc, no SSE/MMX,
# no PIC, and no stack protector.  -mgeneral-regs-only keeps the compiler
# from using vector registers inside interrupt paths.
CFLAGS := -m32 -std=gnu11 -O2 -g \
          -ffreestanding -fno-builtin -fno-stack-protector -fno-common \
          -fno-pic -fno-pie -fno-asynchronous-unwind-tables \
          -mno-red-zone -mno-mmx -mno-sse -mno-sse2 -mgeneral-regs-only \
          -Wall -Wextra -Wno-unused-parameter -Wno-address-of-packed-member \
          $(INCLUDES)
ASFLAGS := -m32 -g -Ikernel/include -Isdk/include -Iboot/common/include -Isystem/shell/include
LDFLAGS := -m elf_i386 -T kernel/arch/$(ARCH)/linker.ld -nostdlib -z noexecstack \
           --build-id=none -Map=$(MAP)
LIBGCC  := $(shell $(CC) -m32 -print-libgcc-file-name)

# --- sources ----------------------------------------------------------
# kernel/core, sched, proc, fs, gfx, lib, mm, net and the shell hold no
# arch-specific code - they build for every target. ARCH_DRIVERS (from
# kernel/arch/$(ARCH)/drivers.mk) selects files under kernel/drivers/.
# tests/kernel holds the in-kernel self-test.
# Everything under kernel/arch/$(ARCH) is that target's own: CPU/platform
# bring-up, page tables and the boot stub.
SRCS_C := $(sort kernel/main.c resources/font8x16.c \
                  $(shell find kernel/core kernel/sched kernel/proc kernel/syscall \
                          kernel/fs kernel/gfx kernel/lib kernel/mm \
                          kernel/net system/shell kernel/tty tests/kernel \
                          desktop -name '*.c') \
                  $(addprefix kernel/drivers/,$(ARCH_DRIVERS)) \
                  $(shell find kernel/arch/$(ARCH) -name '*.c'))
SRCS_S := $(sort $(shell find kernel/arch/$(ARCH) -name '*.S')) desktop/icons.S
OBJS   := $(patsubst %.c,$(BUILD)/%.c.o,$(SRCS_C)) \
          $(patsubst %.S,$(BUILD)/%.S.o,$(SRCS_S))
DEPS   := $(OBJS:.o=.d)
# Seed text stays available even when booting without an initrd.
ROOTFS_HEADER := $(BUILD)/generated/rootfs.h
$(ROOTFS_HEADER): tools/embed_rootfs.py rootfs/README.txt rootfs/system/help.txt rootfs/system/motd.txt
	@mkdir -p $(dir $@)
	python3 $^ > $@

$(BUILD)/kernel/fs/ramfs.c.o: $(ROOTFS_HEADER)
$(BUILD)/kernel/fs/ramfs.c.o: CFLAGS += -I$(BUILD)/generated

# --- host unit tests --------------------------------------------------
HOST_CODECS := libraries/libaudio/decoders libraries/libimage/decoders
HOST_SRCS   := $(sort $(wildcard kernel/fs/*.c) $(wildcard system/shell/*.c) \
                      kernel/proc/elf.c \
                      $(wildcard $(addsuffix /*.c,$(HOST_CODECS))) \
                      kernel/lib/printf.c \
                      $(wildcard tests/host/*.c))
HOST_BIN    := $(BUILD)/tests/ciel-tests
# AddressSanitizer catches filesystem/parser memory bugs on the host, but the
# runtime is not installed everywhere, so probe for it.
HOST_SAN := $(shell echo 'int main(void){return 0;}' | \
              $(CC) -fsanitize=address,undefined -x c - -o /dev/null \
              >/dev/null 2>&1 && echo -fsanitize=address,undefined)
HOST_CFLAGS := -std=gnu11 -g -O1 -Wall -Wextra -Wno-unused-parameter \
               -DCIEL_HOST=1 -Ikernel/include -Isdk/include -Iboot/common/include -Isystem/shell/include \
               $(addprefix -I,$(addsuffix /include,$(HOST_CODECS))) \
               -Itests/host -I$(BUILD)/generated $(HOST_SAN)

.PHONY: all iso kernel resources run run-serial run-headless runvnc vncweb usb-image test check verify-reproducible clean distclean

all: $(ISO) $(BUILD)/compile_commands.json

resources: $(BUILD)/desktop/icons.S.o

$(BUILD)/desktop/icons.S.o: resources/icons/atlas.bin

# --- kernel -----------------------------------------------------------
$(BUILD)/%.c.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/%.S.o: %.S
	@mkdir -p $(dir $@)
	$(CC) $(ASFLAGS) -MMD -MP -c $< -o $@

$(KERNEL): $(OBJS) kernel/arch/$(ARCH)/linker.ld
	@mkdir -p $(dir $@)
	$(LD) $(LDFLAGS) -o $@ $(OBJS) $(LIBGCC)
	@echo "  kernel: $$(stat -c%s $@) bytes"

kernel: $(KERNEL)

# --- isolated userspace and initrd -----------------------------------
include sdk/programs.mk

RAMFS := $(BUILD)/ramfs.tar
SAMPLES := $(STAGE)/media/demo.bmp $(STAGE)/media/demo.wav
$(STAGE)/media/demo.%: tools/gen_sample_%.py
	@mkdir -p $(@D)
	python3 $< $@

# Explicit members keep stale build products out of the boot image.
RAMFS_FILES := $(PROGRAMS) $(MANIFESTS) $(SHARED_LIBS) $(SAMPLES)
$(RAMFS): $(RAMFS_FILES) Makefile $(USER_RULES)
	tar -C $(STAGE) --format=ustar --sort=name --mtime=@0 \
		--owner=0 --group=0 --numeric-owner -cf $@ \
		$(patsubst $(STAGE)/%,%,$(RAMFS_FILES))

# --- BIOS El Torito ISO ------------------------------------------------
$(BOOT_IMAGE): $(KERNEL) $(RAMFS) boot/bios/loader.asm boot/bios/build_image.py
	python3 boot/bios/build_image.py $(KERNEL) $(RAMFS) boot/bios/loader.asm $@

# Map only this build's payload, even if an older staging tree still exists.
$(ISO): $(BOOT_IMAGE) Makefile
	xorriso -as mkisofs -o $@ -volid CIEL \
		--modification-date=2000010100000000 \
		--set_all_file_dates 2000010100000000 \
		-b boot/ciel-boot.img -no-emul-boot -boot-load-size 4 \
		-boot-info-table -graft-points /boot/ciel-boot.img=$(BOOT_IMAGE) >/dev/null 2>&1
	@echo "  image : $@ ($$(stat -c%s $@) bytes)"

iso: $(ISO)

# --- editor support ---------------------------------------------------
$(BUILD)/compile_commands.json: tools/compile_commands.py Makefile $(USER_RULES) \
                               kernel/arch/$(ARCH)/drivers.mk $(SRCS_C) $(HOST_SRCS) \
                               | $(ISO)
	python3 $< $(MAKE_COMMAND) ARCH=$(ARCH) BUILD=$(BUILD) CC="$(CC)" kernel programs $(HOST_BIN) > $@.tmp
	mv $@.tmp $@

# --- running ----------------------------------------------------------
run: $(ISO)
	tools/run.sh

run-serial: $(ISO)
	tools/run.sh --serial-stdio

run-headless: $(ISO)
	tools/run.sh --headless

# Serve the display over VNC instead of opening a local window (VNC := address)
runvnc: $(ISO)
	tools/run.sh --vnc

# Serve password-protected VNC over HTTP/WebSocket on all interfaces (default :6080)
vncweb: $(ISO)
	python3 tools/vncweb.py

usb-image:
	tools/make_usb_image.sh

# --- tests ------------------------------------------------------------
$(HOST_BIN): $(HOST_SRCS) $(ROOTFS_HEADER) $(wildcard kernel/include/ciel/*.h system/shell/include/ciel/*.h) \
             $(wildcard $(addsuffix /include/ciel/*.h,$(HOST_CODECS))) $(wildcard tests/host/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) $(HOST_SRCS) -o $@

test: $(HOST_BIN)
	@$(HOST_BIN)

check: test $(ISO)
	python3 tests/qemu/isolation_image_test.py --kernel $(KERNEL) --initrd $(RAMFS)
	tests/qemu/qemu_test.py --iso $(ISO)
	python3 tests/qemu/text_mode_test.py --iso $(ISO)
	python3 tests/qemu/text_mode_test.py --iso $(ISO) --mem 16
	python3 tests/qemu/text_mode_test.py --iso $(ISO) --mem 8 --no-desktop
	python3 tests/qemu/text_mode_test.py --iso $(ISO) --mem 4 --boot-default --no-desktop
	python3 tests/qemu/text_mode_test.py --iso $(ISO) --mem 16 --vga cirrus --boot-default --no-desktop --retry-desktop
	python3 tests/qemu/low_memory_gui_test.py --iso $(ISO)
	python3 tests/qemu/surface_widget_test.py --iso $(ISO) --mem 8
	python3 tests/qemu/surface_widget_test.py --iso $(ISO) --mem 16
	python3 tests/qemu/actions_test.py --iso $(ISO) --probe
	python3 tests/qemu/actions_test.py --iso $(ISO) --mem 8
	python3 tests/qemu/actions_test.py --iso $(ISO) --mem 16
	python3 tests/qemu/settings_media_test.py --iso $(ISO)
	python3 tests/qemu/shell_features_test.py --iso $(ISO) --mem 8
	python3 tests/qemu/shell_features_test.py --iso $(ISO) --mem 16
	python3 tests/qemu/bootloader_test.py --iso $(ISO)
	python3 tests/qemu/user_process_test.py --iso $(ISO)
	python3 tests/qemu/process_preemption_test.py --iso $(ISO)
	python3 tests/qemu/process_preemption_test.py --iso $(ISO) --mem 8
	python3 tests/qemu/process_preemption_test.py --iso $(ISO) --mem 64 --cpus 2
	python3 tests/qemu/user_spawn_test.py --iso $(ISO)
	python3 tests/qemu/user_spawn_test.py --iso $(ISO) --mem 8
	python3 tests/qemu/dynamic_link_test.py --iso $(ISO) --mem 8
	python3 tests/qemu/dynamic_link_test.py --iso $(ISO) --mem 16
	python3 tests/qemu/dynamic_invalid_test.py --kernel $(KERNEL) \
		--initrd $(RAMFS) --loader boot/bios/loader.asm
	python3 tests/qemu/pcm_test.py --iso $(ISO) --mem 8
	python3 tests/qemu/pcm_test.py --iso $(ISO) --mem 16

# Build the kernel and ISO twice from a clean tree and compare the results.
verify-reproducible:
	@$(MAKE) --no-print-directory clean >/dev/null
	@$(MAKE) --no-print-directory $(ISO) >/dev/null
	@kfirst=$$(sha256sum $(KERNEL) | cut -d' ' -f1); \
	 ifirst=$$(sha256sum $(ISO) | cut -d' ' -f1); \
	 sleep 2; \
	 $(MAKE) --no-print-directory clean >/dev/null; \
	 $(MAKE) --no-print-directory $(ISO) >/dev/null; \
	 ksecond=$$(sha256sum $(KERNEL) | cut -d' ' -f1); \
	 isecond=$$(sha256sum $(ISO) | cut -d' ' -f1); \
	 if [ "$$kfirst" = "$$ksecond" ] && [ "$$ifirst" = "$$isecond" ]; then \
	     echo "reproducible: two clean builds produced an identical kernel and ISO"; \
	     echo "  kernel sha256 $$kfirst"; \
	     echo "  iso    sha256 $$ifirst"; \
	 else \
	     echo "NOT reproducible:"; \
	     echo "  kernel $$kfirst / $$ksecond"; \
	     echo "  iso    $$ifirst / $$isecond"; \
	     exit 1; \
	 fi

clean:
	rm -rf $(BUILD)

distclean: clean

-include $(DEPS)
