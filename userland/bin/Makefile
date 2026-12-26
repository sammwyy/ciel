CC := gcc
LD := ld
ROOT := $(abspath ../..)
BUILD := $(ROOT)/build/userland
LIBC_BUILD := $(ROOT)/build/libc
LIB_BUILD := $(ROOT)/build/userland/lib
LIBC_APPS := cat fdtest spin spawn spawn_badarg multi gui_security surfaceprobe actionsprobe stream \
             libprobe libtamper pcm_demo chainopen chainclose tlsprobe gdprobe \
             gd_consumer_probe versionopen largeprobe
LIBC_ELFS := $(addprefix $(BUILD)/,$(addsuffix .elf,$(LIBC_APPS)))
GUI_APPS := about terminal explorer editor calculator sysinfo control_panel \
            image_viewer media_player taskmgr
GUI_ELFS := $(addprefix $(BUILD)/gui/,$(addsuffix .elf,$(GUI_APPS)))
DYNAMIC_ELFS := $(BUILD)/chainprobe.elf $(BUILD)/versionprobe.elf
DYNAMIC_APPS := image_viewer media_player
STATIC_GUI_APPS := $(filter-out $(DYNAMIC_APPS),$(GUI_APPS))
STATIC_GUI_ELFS := $(addprefix $(BUILD)/gui/,$(addsuffix .elf,$(STATIC_GUI_APPS)))
CFLAGS := -m32 -std=gnu11 -O2 -ffreestanding -fno-builtin \
          -fno-stack-protector -fno-pic -fno-pie -fno-asynchronous-unwind-tables \
          -mno-sse -mno-sse2 -Wall -Wextra -MMD -MP \
          -I$(ROOT)/sdk/include/uapi -I$(ROOT)/libraries/libc/include \
          -I$(ROOT)/userland/lib/include

.PHONY: all
all: $(BUILD)/hello.elf $(BUILD)/fault.elf $(BUILD)/badptr.elf \
     $(BUILD)/echo.elf $(BUILD)/fpu.elf $(BUILD)/io.elf \
     $(BUILD)/df.elf $(BUILD)/textwrite.elf $(LIBC_ELFS) $(GUI_ELFS) \
     $(DYNAMIC_ELFS)

$(LIBC_BUILD)/libciel.a $(LIBC_BUILD)/crt0.o &: \
    $(ROOT)/libraries/libc/Makefile \
    $(wildcard $(ROOT)/libraries/libc/arch/x86/*)
	$(MAKE) -C $(ROOT)/libraries/libc

$(LIB_BUILD)/libcielbmp.so $(LIB_BUILD)/libcielwav.so \
$(LIB_BUILD)/libcielstate.so $(LIB_BUILD)/libcielchain.so \
$(LIB_BUILD)/libcieltls.so $(LIB_BUILD)/libcielrt.so \
$(LIB_BUILD)/libcielgd.so $(LIB_BUILD)/libcielconsumer.so \
$(LIB_BUILD)/libcielversioned.so $(LIB_BUILD)/libcielversionconsumer.so \
$(LIB_BUILD)/libciellarge.so &: \
    $(ROOT)/userland/lib/Makefile $(wildcard $(ROOT)/userland/lib/*.c) \
    $(wildcard $(ROOT)/userland/lib/*.map) \
    $(wildcard $(ROOT)/userland/lib/include/ciel/*.h)
	$(MAKE) -C $(ROOT)/userland/lib

$(BUILD)/%.o: %.c Makefile
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.elf: $(BUILD)/%.o $(ROOT)/sdk/linker/x86.ld
	$(LD) -m elf_i386 -nostdlib -z noexecstack --build-id=none \
		-T $(ROOT)/sdk/linker/x86.ld -o $@ $<

$(LIBC_ELFS): $(BUILD)/%.elf: $(BUILD)/%.o $(LIBC_BUILD)/crt0.o \
                              $(LIBC_BUILD)/libciel.a $(ROOT)/sdk/linker/x86.ld
	$(LD) -m elf_i386 -nostdlib -z noexecstack --build-id=none \
		-T $(ROOT)/sdk/linker/x86.ld -o $@ $(LIBC_BUILD)/crt0.o $< \
		$(LIBC_BUILD)/libciel.a

$(STATIC_GUI_ELFS): $(BUILD)/gui/%.elf: $(BUILD)/%.o $(LIBC_BUILD)/crt0.o \
                              $(LIBC_BUILD)/libciel.a $(ROOT)/sdk/linker/x86.ld
	@mkdir -p $(BUILD)/gui
	$(LD) -m elf_i386 -nostdlib -z noexecstack --build-id=none \
		-T $(ROOT)/sdk/linker/x86.ld -o $@ $(LIBC_BUILD)/crt0.o $< \
		$(LIBC_BUILD)/libciel.a

$(BUILD)/gui/image_viewer.elf: $(BUILD)/image_viewer.o \
    $(LIBC_BUILD)/crt0.o $(LIBC_BUILD)/libciel.a \
    $(LIB_BUILD)/libcielbmp.so $(ROOT)/sdk/linker/x86.ld
	@mkdir -p $(BUILD)/gui
	$(LD) -m elf_i386 -nostdlib -z noexecstack -z now --build-id=none \
		--no-dynamic-linker --hash-style=sysv -T $(ROOT)/sdk/linker/x86.ld -o $@ \
		$(LIBC_BUILD)/crt0.o $(BUILD)/image_viewer.o \
		$(LIBC_BUILD)/libciel.a -L$(LIB_BUILD) -lcielbmp

$(BUILD)/gui/media_player.elf: $(BUILD)/media_player.o \
    $(LIBC_BUILD)/crt0.o $(LIBC_BUILD)/libciel.a \
    $(LIB_BUILD)/libcielwav.so $(ROOT)/sdk/linker/x86.ld
	@mkdir -p $(BUILD)/gui
	$(LD) -m elf_i386 -nostdlib -z noexecstack -z now --build-id=none \
		--no-dynamic-linker --hash-style=sysv -T $(ROOT)/sdk/linker/x86.ld -o $@ \
		$(LIBC_BUILD)/crt0.o $(BUILD)/media_player.o \
		$(LIBC_BUILD)/libciel.a -L$(LIB_BUILD) -lcielwav

$(BUILD)/chainprobe.elf: $(BUILD)/chainprobe.o $(LIBC_BUILD)/crt0.o \
    $(LIBC_BUILD)/libciel.a $(LIB_BUILD)/libcielchain.so $(ROOT)/sdk/linker/x86.ld Makefile
	$(LD) -m elf_i386 -nostdlib -z noexecstack -z now --build-id=none \
		--no-dynamic-linker --hash-style=gnu -rpath-link $(LIB_BUILD) \
		-T $(ROOT)/sdk/linker/x86.ld -o $@ \
		$(LIBC_BUILD)/crt0.o $(BUILD)/chainprobe.o \
		$(LIBC_BUILD)/libciel.a -L$(LIB_BUILD) -lcielchain

$(BUILD)/versionprobe.elf: $(BUILD)/versionprobe.o $(LIBC_BUILD)/crt0.o \
    $(LIBC_BUILD)/libciel.a $(LIB_BUILD)/libcielversioned.so $(ROOT)/sdk/linker/x86.ld Makefile
	$(LD) -m elf_i386 -nostdlib -z noexecstack -z now --build-id=none \
		--no-dynamic-linker --hash-style=gnu -rpath-link $(LIB_BUILD) \
		-T $(ROOT)/sdk/linker/x86.ld -o $@ \
		$(LIBC_BUILD)/crt0.o $(BUILD)/versionprobe.o \
		$(LIBC_BUILD)/libciel.a -L$(LIB_BUILD) -lcielversioned

-include $(wildcard $(BUILD)/*.d)
