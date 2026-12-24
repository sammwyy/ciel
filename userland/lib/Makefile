CC := gcc
LD := ld
ROOT := $(abspath ../..)
BUILD := $(ROOT)/build/userland/lib
CFLAGS := -m32 -std=gnu11 -O2 -ffreestanding -fno-builtin \
          -fno-stack-protector -fPIC -fno-asynchronous-unwind-tables \
          -mno-sse -mno-sse2 -Wall -Wextra -Iinclude \
          -I$(ROOT)/kernel/include/uapi
LIBS := $(BUILD)/libcielbmp.so $(BUILD)/libcielwav.so \
        $(BUILD)/libcielstate.so $(BUILD)/libcielchain.so \
        $(BUILD)/libcieltls.so $(BUILD)/libcielrt.so \
        $(BUILD)/libcielgd.so $(BUILD)/libcielconsumer.so \
        $(BUILD)/libcielversioned.so $(BUILD)/libcielversionconsumer.so \
        $(BUILD)/libciellarge.so

.PHONY: all
all: $(LIBS)

$(BUILD)/%.o: %.c Makefile
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/libcielbmp.so: $(BUILD)/bmp.o Makefile
	$(LD) -m elf_i386 -shared -nostdlib -z noexecstack -z now \
		--hash-style=sysv --build-id=none -soname libcielbmp.so \
		-o $@ $<

$(BUILD)/libcielwav.so: $(BUILD)/wav.o Makefile
	$(LD) -m elf_i386 -shared -nostdlib -z noexecstack -z now \
		--hash-style=sysv --build-id=none -soname libcielwav.so \
		-o $@ $<

$(BUILD)/libcielstate.so: $(BUILD)/state.o Makefile
	$(LD) -m elf_i386 -shared -nostdlib -z noexecstack -z now \
		--hash-style=gnu --build-id=none -soname libcielstate.so \
		-o $@ $<

$(BUILD)/libcielchain.so: $(BUILD)/chain.o $(BUILD)/libcielstate.so Makefile
	$(LD) -m elf_i386 -shared -nostdlib -z noexecstack -z now \
		--hash-style=sysv --build-id=none -soname libcielchain.so \
		-o $@ $(BUILD)/chain.o -L$(BUILD) -lcielstate

$(BUILD)/tls.o: tls.c Makefile
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -ftls-model=initial-exec -c $< -o $@

$(BUILD)/libcieltls.so: $(BUILD)/tls.o Makefile
	$(LD) -m elf_i386 -shared -nostdlib -z noexecstack -z now \
		--hash-style=gnu --build-id=none -soname libcieltls.so \
		-o $@ $<

$(BUILD)/libcielrt.so: $(BUILD)/tls_runtime.o Makefile
	$(LD) -m elf_i386 -shared -nostdlib -z noexecstack -z now \
		--hash-style=gnu --build-id=none -soname libcielrt.so \
		-o $@ $<

$(BUILD)/libcielgd.so: $(BUILD)/gd.o $(BUILD)/libcielrt.so Makefile
	$(LD) -m elf_i386 -shared -nostdlib -z noexecstack -z now \
		--hash-style=gnu --build-id=none -soname libcielgd.so \
		-o $@ $(BUILD)/gd.o -L$(BUILD) -lcielrt

$(BUILD)/libcielconsumer.so: $(BUILD)/gd_consumer.o \
    $(BUILD)/libcielgd.so $(BUILD)/libcielrt.so Makefile
	$(LD) -m elf_i386 -shared -nostdlib -z noexecstack -z now \
		--hash-style=gnu --build-id=none -soname libcielconsumer.so \
		-o $@ $(BUILD)/gd_consumer.o -L$(BUILD) -lcielgd -lcielrt

$(BUILD)/libcielversioned.so: $(BUILD)/versioned.o versioned.map Makefile
	$(LD) -m elf_i386 -shared -nostdlib -z noexecstack -z now \
		--hash-style=gnu --build-id=none -soname libcielversioned.so \
		--version-script=versioned.map -o $@ $(BUILD)/versioned.o

$(BUILD)/libcielversionconsumer.so: $(BUILD)/version_consumer.o \
    $(BUILD)/libcielversioned.so Makefile
	$(LD) -m elf_i386 -shared -nostdlib -z noexecstack -z now \
		--hash-style=gnu --build-id=none \
		-soname libcielversionconsumer.so -o $@ \
		$(BUILD)/version_consumer.o -L$(BUILD) -lcielversioned

$(BUILD)/libciellarge.so: $(BUILD)/large.o Makefile
	$(LD) -m elf_i386 -shared -nostdlib -z noexecstack -z now \
		--hash-style=gnu --build-id=none -soname libciellarge.so \
		-o $@ $<
