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
$(UI_LIBS) $(STATIC_LIBS): libraries/libraries.mk
	@mkdir -p $(@D)
	$(RM) $@
	$(AR) rcsD $@ $(filter %.o,$^)

MEDIA_LIBS := $(SHARED)/libcielbmp.so $(SHARED)/libcielwav.so
$(MEDIA_LIBS): HASH_STYLE := sysv
$(SHARED)/libcielbmp.so: $(USER_OBJ)/pic/libraries/libimage/bmp.o
$(SHARED)/libcielwav.so: $(USER_OBJ)/pic/libraries/libaudio/wav.o
