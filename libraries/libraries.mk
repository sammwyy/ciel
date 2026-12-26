# Static runtime and shared media libraries for Ciel programs.
UI_LIBS := $(USER_LIB)/libui.a $(USER_LIB)/libgfx.a
STATIC_LIBS := $(USER_LIB)/libciel.a $(USER_LIB)/libc.a
$(USER_LIB)/libui.a: $(USER_OBJ)/libraries/libui/ui.o \
                     $(USER_OBJ)/libraries/libui/widgets.o
$(USER_LIB)/libgfx.a: $(USER_OBJ)/libraries/libgfx/canvas.o \
                      $(USER_OBJ)/libraries/libgfx/icons.o \
                      $(USER_OBJ)/resources/font8x16.o
$(USER_LIB)/libciel.a: $(USER_OBJ)/libraries/libciel/arch/$(ARCH)/syscall.o \
                        $(USER_OBJ)/libraries/libciel/paths.o
$(USER_LIB)/libc.a: $(USER_OBJ)/libraries/libc/string.o

# Recreate each archive so removed members cannot survive an incremental build.
$(USER_LIB)/libdl.a: $(USER_OBJ)/libraries/libciel/dl.o
$(USER_LIB)/libmath.a: $(USER_OBJ)/libraries/libc/math.o
$(UI_LIBS) $(STATIC_LIBS) $(USER_LIB)/libdl.a $(USER_LIB)/libmath.a: libraries/libraries.mk
	@mkdir -p $(@D)
	$(RM) $@
	$(AR) rcsD $@ $(filter %.o,$^)

MEDIA_LIBS := $(SHARED)/libcielbmp.so $(SHARED)/libcielwav.so $(SHARED)/libmath.so.1
$(SHARED)/libmath.so.1: $(USER_OBJ)/pic/libraries/libc/math.o
SDK_NAMES := $(patsubst $(SHARED)/%.so.1,$(USER_LIB)/%.so,$(filter %.so.1,$(MEDIA_LIBS)))
$(SDK_NAMES): $(USER_LIB)/%.so: $(SHARED)/%.so.1
	@mkdir -p $(@D)
	printf 'INPUT ( %s )\n' $(@F).1 > $@
$(USER_LIB)/libm.a $(USER_LIB)/libm.so: libraries/libraries.mk
	@mkdir -p $(@D)
	printf 'INPUT ( libmath%s )\n' $(suffix $@) > $@
$(MEDIA_LIBS): HASH_STYLE := sysv
$(SHARED)/libcielbmp.so: $(USER_OBJ)/pic/libraries/libimage/bmp.o
$(SHARED)/libcielwav.so: $(USER_OBJ)/pic/libraries/libaudio/wav.o
