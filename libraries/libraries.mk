# Static runtime and shared media libraries for Ciel programs.
STATIC_LIBS := $(USER_LIB)/libciel.a
$(USER_LIB)/libciel.a: $(USER_OBJ)/libraries/libc/arch/$(ARCH)/syscall.o \
                       $(USER_OBJ)/libraries/libc/ui.o \
                       $(USER_OBJ)/libraries/libc/string.o \
                       $(USER_OBJ)/libraries/libc/widgets.o \
                       $(USER_OBJ)/kernel/gfx/font8x16.o \
                       $(USER_OBJ)/libraries/libc/widgets_icons.o
	@mkdir -p $(@D)
	$(AR) rcsD $@ $^

MEDIA_LIBS := $(SHARED)/libcielbmp.so $(SHARED)/libcielwav.so
$(MEDIA_LIBS): HASH_STYLE := sysv
$(SHARED)/libcielbmp.so: $(USER_OBJ)/pic/libraries/libimage/bmp.o
$(SHARED)/libcielwav.so: $(USER_OBJ)/pic/libraries/libaudio/wav.o
