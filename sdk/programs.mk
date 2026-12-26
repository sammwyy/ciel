# Ring-3 builds use only published ABI and library headers.
USER_OBJ := $(BUILD)/obj
USER_LIB := $(BUILD)/lib
STAGE := $(BUILD)/ramfs
SHARED := $(STAGE)/lib
CRT := $(USER_OBJ)/sdk/crt/$(ARCH)/crt0.o
USER_SCRIPT := sdk/linker/$(ARCH).ld
USER_CFLAGS := -m32 -std=gnu11 -O2 -ffreestanding -fno-builtin \
               -fno-stack-protector -fno-asynchronous-unwind-tables \
               -mno-sse -mno-sse2 -Wall -Wextra -MMD -MP \
               -Isdk/include/uapi -Ilibraries/libc/include -Ilibraries/libciel/include \
               -Ilibraries/libgfx/include -Ilibraries/libui/include \
               -Ilibraries/libimage/include -Ilibraries/libaudio/include
USER_LDFLAGS := -m elf_i386 -nostdlib -z noexecstack --build-id=none
USER_RULES := sdk/programs.mk libraries/libraries.mk tests/userspace/probes.mk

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

# One directory per application. The directory name is its installed ID.
GUI_APPS := about terminal explorer editor calculator sysinfo control_panel \
            image_viewer media_player taskmgr
COREUTILS := cat echo
EXAMPLES := hello pcm_demo
GUI_ELFS := $(addprefix $(STAGE)/gui/,$(addsuffix .elf,$(GUI_APPS)))
MANIFESTS := $(GUI_ELFS:.elf=.app)
UTIL_ELFS := $(addprefix $(STAGE)/,$(addsuffix .elf,$(COREUTILS)))
EXAMPLE_ELFS := $(addprefix $(STAGE)/,$(addsuffix .elf,$(EXAMPLES)))
PROGRAMS := $(UTIL_ELFS) $(EXAMPLE_ELFS) $(PROBE_ELFS) $(GUI_ELFS)
SHARED_LIBS := $(MEDIA_LIBS) $(PROBE_LIBS)

$(MANIFESTS): $(STAGE)/gui/%.app: apps/%/manifest.app
	@mkdir -p $(@D)
	cp $< $@

$(GUI_ELFS): $(STAGE)/gui/%.elf: $(USER_OBJ)/apps/%/main.o $(UI_LIBS)
$(UTIL_ELFS): $(STAGE)/%.elf: $(USER_OBJ)/system/coreutils/%.o
$(EXAMPLE_ELFS): $(STAGE)/%.elf: $(USER_OBJ)/sdk/examples/%.o
$(PROBE_ELFS): $(STAGE)/%.elf: $(USER_OBJ)/tests/userspace/%.o

# Raw syscall examples and isolation probes provide their own _start.
RAW_ELFS := $(addprefix $(STAGE)/,$(addsuffix .elf,hello echo $(RAW_PROBES)))
$(filter-out $(RAW_ELFS),$(PROGRAMS)): $(CRT) $(STATIC_LIBS)

$(STAGE)/gui/image_viewer.elf: $(SHARED)/libcielbmp.so
$(STAGE)/gui/media_player.elf: $(SHARED)/libcielwav.so
$(STAGE)/gui/%.elf: HASH_STYLE := sysv

$(PROGRAMS): $(USER_SCRIPT) $(USER_RULES)
	@mkdir -p $(@D)
	$(LD) $(USER_LDFLAGS) -T $(USER_SCRIPT) -o $@ \
		$(if $(filter %.so,$^),-z now --no-dynamic-linker --hash-style=$(HASH_STYLE) -rpath-link $(SHARED)) \
		$(filter $(CRT),$^) $(filter-out $(CRT),$(filter %.o,$^)) \
		$(filter %.a,$^) $(filter %.so,$^)

HASH_STYLE := gnu
$(SHARED_LIBS): $(USER_RULES)
	@mkdir -p $(@D)
	$(LD) $(USER_LDFLAGS) -shared -z now --hash-style=$(HASH_STYLE) \
		-soname $(@F) $(addprefix --version-script=,$(filter %.map,$^)) \
		-o $@ $(filter %.o %.so,$^)

.PHONY: programs
programs: $(PROGRAMS) $(MANIFESTS) $(SHARED_LIBS)

-include $(shell find $(USER_OBJ) -name '*.d' 2>/dev/null)
