# Static runtime and shared media libraries for Ciel programs.
UI_LIBS := $(USER_LIB)/libui.a $(USER_LIB)/libgfx.a $(USER_LIB)/libfont.a
UI_SHARED := $(SHARED)/libui.so.1 $(SHARED)/libgfx.so.1 $(SHARED)/libfont.so.1
STATIC_LIBS := $(USER_LIB)/libciel.a $(USER_LIB)/libc.a
RUNTIME_SHARED := $(USER_OBJ)/libraries/libc/start.o $(SHARED)/libciel.so.1 $(SHARED)/libc.so.1
$(USER_OBJ)/libraries/libciel/arch/$(ARCH)/syscall.o \
$(USER_OBJ)/pic/libraries/libciel/arch/$(ARCH)/syscall.o: private USER_CFLAGS += -Ilibraries/libc/standard
BEAR := third_party/bearssl
MBED := third_party/mbedtls
CC_HEADERS := $(shell $(CC) -print-file-name=include)
# GNU make wildcards follow LC_COLLATE; link objects in byte order.
BEAR_SRC := $(filter-out $(BEAR)/src/rand/sysrng.c,$(sort $(wildcard $(BEAR)/src/*/*.c)))
BEAR_OBJ := $(patsubst %.c,$(USER_OBJ)/%.o,$(BEAR_SRC))
SSL_OBJ := $(filter $(USER_OBJ)/$(BEAR)/src/ssl/%,$(BEAR_OBJ))
SHA_OBJ := $(USER_OBJ)/third_party/sha-intrinsics/sha256-x86.o
CRYPTO_OBJ := $(addprefix $(USER_OBJ)/libraries/libcrypto/,random.o memory.o hash.o features.o kdf.o aead.o ctr.o tpm.o) $(SHA_OBJ)
CRYPTO_CORE := $(CRYPTO_OBJ) $(filter-out $(SSL_OBJ),$(BEAR_OBJ))
CRYPTO_PIC := $(CRYPTO_CORE:$(USER_OBJ)/%=$(USER_OBJ)/pic/%)
$(SHA_OBJ) $(USER_OBJ)/pic/third_party/sha-intrinsics/sha256-x86.o: private USER_CFLAGS += -msse4.1 -msha -mstackrealign
$(BEAR_OBJ) $(CRYPTO_OBJ) $(CRYPTO_PIC) $(USER_OBJ)/libraries/libtls/client.o: private USER_CFLAGS += \
    -Os -ffunction-sections -fdata-sections -I$(BEAR)/inc -I$(BEAR)/src \
    -Ilibraries/libtls/compat -DBR_USE_URANDOM=0 -DBR_USE_GETENTROPY=0 \
    -DBR_USE_UNIX_TIME=0 -DBR_AES_X86NI=1 -DBR_SSE2=0 -DBR_RDRAND=0 -DCIEL_SHA_DISPATCH
# Both link modes use the same small PIC providers. Trim unused Monocypher
# algorithms even when an SDK client does not request section GC.
MONO_OBJ := $(addprefix $(USER_OBJ)/pic/,libraries/libcrypto/monocypher.o \
             third_party/monocypher/monocypher.o third_party/monocypher/monocypher-ed25519.o)
MONO_LIB := $(USER_OBJ)/libraries/libcrypto/curve-kdf.o
$(MONO_OBJ): private USER_CFLAGS += -Ithird_party -Os -ffunction-sections -fdata-sections
$(MONO_LIB): $(MONO_OBJ)
	@mkdir -p $(@D)
	$(LD) $(USER_LDFLAGS) -r --gc-sections \
	    $(addprefix -uciel_,blake2b argon2id ed25519_public ed25519_sign ed25519_verify x25519_public x25519) \
	    -o $@.tmp $^
	$(OBJCOPY) --strip-unneeded --wildcard --localize-symbol='crypto_*' $@.tmp $@
	$(RM) $@.tmp
SHA3_OBJ := $(USER_OBJ)/pic/$(MBED)/library/sha3.o $(USER_OBJ)/pic/libraries/libcrypto/sha3.o
MBED_FLAGS := -Os -nostdinc -isystem $(CC_HEADERS) -Ilibraries/libtls/port -Ilibraries/libtls/compat \
    -I$(MBED)/include -I$(MBED)/library -DMBEDTLS_CONFIG_FILE='"config.h"'
$(SHA3_OBJ): private USER_CFLAGS += $(MBED_FLAGS) -DMBEDTLS_SHA3_C \
    -Dmbedtls_platform_zeroize=ciel_secret_clear -DMBEDTLS_SHA3_PI_UNROLL=0 -DMBEDTLS_SHA3_RHO_UNROLL=0
$(USER_LIB)/libcrypto.a: $(CRYPTO_CORE) $(SHA3_OBJ) $(MONO_LIB)
$(SHARED)/libcrypto.so.1: $(CRYPTO_PIC) $(SHA3_OBJ) $(MONO_LIB) $(SHARED)/libciel.so.1 $(SHARED)/libc.so.1 libraries/libcrypto/exports.map $(LIBGCC)
$(SHARED)/libcrypto.so.1 $(SHARED)/libtls.so.1: private USER_LDFLAGS += --gc-sections --exclude-libs ALL
ifeq ($(PROFILE),minimal)
$(USER_LIB)/libtls.a: $(USER_OBJ)/libraries/libtls/client.o $(SSL_OBJ)
TLS_LINK := $(USER_LIB)/libtls.a $(USER_LIB)/libcrypto.a $(LIBGCC)
HTTP_LINK := $(USER_LIB)/libhttp.a $(USER_LIB)/libdeflate.a $(TLS_LINK)
else
TLS_UNUSED := psa_crypto_aead aes gcm chachapoly chacha20 poly1305 sha3
TLS_SRC := $(filter-out $(addprefix $(MBED)/library/,$(addsuffix .c,$(TLS_UNUSED))),$(sort $(wildcard $(MBED)/library/*.c)))
TLS_PIC := $(patsubst %.c,$(USER_OBJ)/pic/%.o,$(TLS_SRC) libraries/libtls/modern.c libraries/libtls/provider.c)
$(TLS_PIC): private USER_CFLAGS += $(MBED_FLAGS) -ffunction-sections -fdata-sections -I$(BUILD)/generated
$(BUILD)/generated/tls_roots.h: tools/tls_roots.py libraries/libtls/cacert.pem
	@mkdir -p $(@D)
	python3 $^ > $@.tmp && mv $@.tmp $@
$(USER_OBJ)/pic/libraries/libtls/modern.o: $(BUILD)/generated/tls_roots.h
# Retain only the TLS API and its dependencies, even when an SDK caller
# links without section GC. The private PSA driver supports records only.
$(USER_OBJ)/libraries/libtls/client-static.o: $(TLS_PIC) libraries/libraries.mk
	@mkdir -p $(@D)
	$(LD) $(USER_LDFLAGS) -r --gc-sections $(addprefix -uciel_tls_,open open_fd read write close error) \
		-o $@.tmp $(TLS_PIC)
	$(OBJCOPY) --strip-unneeded $@.tmp $@
	$(RM) $@.tmp
$(USER_LIB)/libtls.a: $(USER_OBJ)/libraries/libtls/client-static.o
$(SHARED)/libtls.so.1: $(TLS_PIC) $(SHARED)/libcrypto.so.1 $(SHARED)/libciel.so.1 \
                        $(SHARED)/libc.so.1 libraries/libtls/exports.map $(LIBGCC)
TLS_LINK := $(SHARED)/libtls.so.1 $(LIBGCC)
HTTP_LINK := $(SHARED)/libhttp.so.1
endif
$(USER_OBJ)/libraries/libciel/transport.o $(USER_OBJ)/pic/libraries/libciel/transport.o: private USER_CFLAGS += -Ilibraries/libc/standard -Os
$(USER_OBJ)/libraries/libciel/runner.o $(USER_OBJ)/pic/libraries/libciel/runner.o: private USER_CFLAGS += -Ilibraries/libc/standard -Os
$(USER_LIB)/libciel.a: $(USER_OBJ)/libraries/libciel/transport.o $(USER_OBJ)/libraries/libciel/runner.o
CODEC_LIBC := -Ilibraries/libc/standard
include libraries/codecs.mk
USER_CFLAGS += $(CODEC_INCLUDES)
PACK_LIBS := $(addprefix $(USER_LIB)/,libdeflate.a libzip.a libtar.a) $(CODEC_LIBS)
$(USER_OBJ)/libraries/libdeflate/deflate.o $(USER_OBJ)/pic/libraries/libdeflate/deflate.o \
$(USER_OBJ)/libraries/archive/%.o $(USER_OBJ)/pic/libraries/archive/%.o: private USER_CFLAGS += -Ilibraries/libc/standard -Os
$(USER_LIB)/libdeflate.a: $(USER_OBJ)/libraries/libdeflate/deflate.o
$(USER_OBJ)/libraries/archive/%.o $(USER_OBJ)/pic/libraries/archive/%.o: private USER_CFLAGS += -I$(BEAR)/inc
$(USER_LIB)/libzip.a: $(addprefix $(USER_OBJ)/libraries/archive/,zip.o zip_write.o zip_codec.o reader.o codecs.o)
$(USER_LIB)/libtar.a: $(addprefix $(USER_OBJ)/libraries/archive/,tar.o tar_write.o reader.o codecs.o)
$(SHARED)/libdeflate.so.1: $(USER_OBJ)/pic/libraries/libdeflate/deflate.o $(SHARED)/libc.so.1
$(SHARED)/libciel.so.1: $(USER_OBJ)/pic/libraries/libciel/transport.o $(USER_OBJ)/pic/libraries/libciel/runner.o \
                       $(USER_OBJ)/pic/libraries/libciel/dl.o
$(USER_LIB)/libhttp.a: $(USER_OBJ)/libraries/libhttp/client.o
$(USER_LIB)/libtext.a: $(USER_OBJ)/libraries/libtext/document.o $(USER_OBJ)/libraries/libtext/pool.o
$(USER_OBJ)/libraries/libui/msgbox.o $(USER_OBJ)/pic/libraries/libui/msgbox.o: private USER_CFLAGS += -Ilibraries/libc/standard -Os
$(USER_OBJ)/libraries/libfont/truetype.o $(USER_OBJ)/pic/libraries/libfont/truetype.o: private USER_CFLAGS += -Ilibraries/libc/standard -Os
$(USER_OBJ)/pic/libraries/libui/%.o $(USER_OBJ)/pic/libraries/libgfx/%.o \
$(USER_OBJ)/pic/libraries/libfont/%.o $(USER_OBJ)/pic/libraries/libtext/%.o: private USER_CFLAGS += -Os
UI_OBJECTS := ui.o chooser.o input.o file_dialog.o file_portal.o widgets.o menu.o \
              controls.o display.o views.o choices.o msgbox.o
GFX_OBJECTS := canvas.o reader.o icons.o
FONT_OBJECTS := font.o truetype.o library.o
$(USER_LIB)/libui.a: $(addprefix $(USER_OBJ)/libraries/libui/,$(UI_OBJECTS))
$(USER_OBJ)/libraries/libgfx/reader.o $(USER_OBJ)/pic/libraries/libgfx/reader.o: private USER_CFLAGS += -Ilibraries/libc/standard -Os
$(USER_LIB)/libgfx.a: $(addprefix $(USER_OBJ)/libraries/libgfx/,$(GFX_OBJECTS))
$(USER_LIB)/libfont.a: $(addprefix $(USER_OBJ)/libraries/libfont/,$(FONT_OBJECTS)) \
                       $(USER_OBJ)/resources/font8x16.o
$(USER_OBJ)/libraries/%.o: USER_CFLAGS += -ffunction-sections -fdata-sections
$(USER_OBJ)/libraries/libciel/desktop_client.o $(USER_OBJ)/pic/libraries/libciel/desktop_client.o: private USER_CFLAGS += -Ilibraries/libc/standard -Os
$(USER_LIB)/libciel.a: $(USER_OBJ)/libraries/libciel/arch/$(ARCH)/syscall.o \
                        $(USER_OBJ)/libraries/libciel/arch/$(ARCH)/handlers.o \
                        $(USER_OBJ)/libraries/libciel/arch/$(ARCH)/session.o \
                        $(USER_OBJ)/libraries/libciel/desktop_client.o \
                        $(USER_OBJ)/libraries/libciel/paths.o $(USER_OBJ)/libraries/libciel/errors.o
LIBC_OBJECTS := string.o strings.o text.o errno.o heap.o io.o convert.o process.o stdio.o printf.o pthread.o start.o
LIBC_OBJECTS += inet.o socket.o tty.o signal.o vt.o tls.o
LIBC_OBJECTS += strtod.o locale.o calendar.o temp.o scan.o wchar.o
JUMP_OBJECTS := $(addprefix $(USER_OBJ)/third_party/musl/setjmp/i386/,setjmp.o longjmp.o)
$(JUMP_OBJECTS): $(USER_OBJ)/%.o: %.s
	@mkdir -p $(@D)
	$(CC) -m32 -c $< -o $@
LIBC_PORT := third_party/musl/internal/floatscan.o
$(USER_OBJ)/$(LIBC_PORT) $(USER_OBJ)/pic/$(LIBC_PORT): private USER_CFLAGS += -Wno-sign-compare
LIBC_PORT += $(patsubst %.c,%.o,$(wildcard third_party/musl/time/*.c))
$(USER_LIB)/libc.a: $(addprefix $(USER_OBJ)/,$(LIBC_PORT)) $(JUMP_OBJECTS)
$(SHARED)/libc.so.1: $(addprefix $(USER_OBJ)/pic/,$(LIBC_PORT)) $(JUMP_OBJECTS)
$(USER_OBJ)/libraries/libc/printf.o $(USER_OBJ)/pic/libraries/libc/printf.o: private USER_CFLAGS += \
    -isystem third_party/nanoprintf
$(USER_OBJ)/libraries/libc/%.o $(USER_OBJ)/pic/libraries/libc/%.o: private USER_CFLAGS += \
    -Ilibraries/libc/standard -nostdinc -isystem $(CC_HEADERS) -Os
$(USER_OBJ)/libraries/libc/%.o: private USER_CFLAGS += -ffunction-sections -fdata-sections
$(USER_LIB)/libc.a: $(addprefix $(USER_OBJ)/libraries/libc/,$(LIBC_OBJECTS))

# Recreate each archive so removed members cannot survive an incremental build.
$(USER_LIB)/libdl.a: $(USER_OBJ)/libraries/libciel/dl.o
$(USER_LIB)/libpe32.a: $(USER_OBJ)/libraries/libpe32/pe32.o
$(USER_OBJ)/libraries/libpe32/%.o $(USER_OBJ)/pic/libraries/libpe32/%.o: private USER_CFLAGS += -Ilibraries/libc/standard -Os
MATH_OBJECTS := $(patsubst %.c,%.o,$(sort $(wildcard third_party/musl/math/*.c))) libraries/libc/math.o
$(USER_OBJ)/third_party/musl/%.o $(USER_OBJ)/pic/third_party/musl/%.o: private USER_CFLAGS += \
    -nostdinc -isystem $(CC_HEADERS) -Ilibraries/libc/math_port -Ilibraries/libc/standard \
    -include features.h -Os -fexcess-precision=standard -Wno-unused-but-set-variable -Wno-parentheses
$(USER_LIB)/libmath.a: $(addprefix $(USER_OBJ)/,$(MATH_OBJECTS))
$(USER_OBJ)/libraries/libpng/png.o $(USER_OBJ)/pic/libraries/libpng/png.o: private USER_CFLAGS += -Os -Ilibraries/libc/standard
$(USER_OBJ)/libraries/libjpeg/jpeg.o $(USER_OBJ)/pic/libraries/libjpeg/jpeg.o \
$(USER_OBJ)/third_party/tjpgd/tjpgd.o $(USER_OBJ)/pic/third_party/tjpgd/tjpgd.o: private USER_CFLAGS += -Os
$(USER_OBJ)/pic/third_party/tjpgd/tjpgd.o: private USER_CFLAGS += -fvisibility=hidden
$(USER_LIB)/libbmp.a: $(USER_OBJ)/libraries/libimage/bmp.o
$(USER_LIB)/libpng.a: $(USER_OBJ)/libraries/libpng/png.o
$(USER_LIB)/libjpeg.a: $(USER_OBJ)/libraries/libjpeg/jpeg.o $(USER_OBJ)/third_party/tjpgd/tjpgd.o
DATA_LIBS := $(addprefix $(USER_LIB)/,libini.a libjson.a libxml.a libhtml.a libcss.a libmidi.a)
DATA_LIBS += $(USER_LIB)/libpdf.a $(USER_LIB)/liboffice.a
ifeq ($(WINRUN),1)
DATA_LIBS += $(USER_LIB)/libpe32.a
endif
$(USER_OBJ)/libraries/libpdf/%.o $(USER_OBJ)/pic/libraries/libpdf/%.o \
$(USER_OBJ)/libraries/liboffice/%.o $(USER_OBJ)/pic/libraries/liboffice/%.o: private USER_CFLAGS += -Ilibraries/libc/standard -Os
$(USER_LIB)/libpdf.a: $(addprefix $(USER_OBJ)/libraries/libpdf/,objects.o render.o)
$(USER_LIB)/liboffice.a: $(addprefix $(USER_OBJ)/libraries/liboffice/,office.o pictures.o)
$(USER_OBJ)/libraries/libmidi/%.o $(USER_OBJ)/pic/libraries/libmidi/%.o: private USER_CFLAGS += -Os
$(USER_LIB)/libmidi.a: $(addprefix $(USER_OBJ)/libraries/libmidi/,bank.o midi.o)
$(USER_OBJ)/libraries/libgameng/%.o $(USER_OBJ)/pic/libraries/libgameng/%.o: private USER_CFLAGS += -Os -Ilibraries/libc/standard
$(USER_LIB)/libgameng.a: $(addprefix $(USER_OBJ)/libraries/libgameng/,engine.o gfx.o audio.o cards.o)
$(USER_OBJ)/libraries/libgl/%.o $(USER_OBJ)/pic/libraries/libgl/%.o: private USER_CFLAGS += -O2 -Ilibraries/libc/standard -ffunction-sections -fdata-sections
$(USER_LIB)/libgl.a: $(addprefix $(USER_OBJ)/libraries/libgl/,math.o context.o raster.o)
$(USER_OBJ)/libraries/libhtml/%.o $(USER_OBJ)/pic/libraries/libhtml/%.o \
$(USER_OBJ)/libraries/libcss/%.o $(USER_OBJ)/pic/libraries/libcss/%.o: private USER_CFLAGS += -Os
$(USER_LIB)/libhtml.a: $(USER_OBJ)/libraries/libhtml/html.o
$(USER_LIB)/libcss.a: $(USER_OBJ)/libraries/libcss/css.o
$(USER_OBJ)/libraries/libini/%.o $(USER_OBJ)/libraries/libjson/%.o \
$(USER_OBJ)/libraries/libxml/%.o $(USER_OBJ)/pic/libraries/libxml/%.o: private USER_CFLAGS += -Ilibraries/libc/standard -Os
$(USER_LIB)/libini.a: $(USER_OBJ)/libraries/libini/ini.o
$(USER_LIB)/libjson.a: $(USER_OBJ)/libraries/libjson/json.o
$(USER_LIB)/libxml.a: $(USER_OBJ)/libraries/libxml/xml.o
$(UI_LIBS) $(STATIC_LIBS) $(PACK_LIBS) $(DATA_LIBS) $(USER_LIB)/libgameng.a $(USER_LIB)/libgl.a $(USER_LIB)/libdl.a $(USER_LIB)/libmath.a \
$(USER_LIB)/libcrypto.a $(USER_LIB)/libtls.a $(USER_LIB)/libhttp.a $(USER_LIB)/libtext.a \
$(USER_LIB)/libbmp.a $(USER_LIB)/libpng.a $(USER_LIB)/libjpeg.a: libraries/libraries.mk
	@mkdir -p $(@D)
	$(RM) $@
	$(AR) rcsD $@ $(filter %.o,$^)

AUDIO_CODECS := wav
PUBLIC := c ciel math media image audio bmp crypto deflate font gfx ui
ifeq ($(WINRUN),1)
PUBLIC += pe32
endif
ifneq ($(PROFILE),minimal)
AUDIO_CODECS += vorbis mp3 flac
PUBLIC += cielstb webp tls http bzip2 lzma zstd gameng midi archive text xml html pdf office pkg diskfmt
ifeq ($(filter desktop,$(PROFILE)),)
PUBLIC += arcade gl
endif
CODEC_LINK := $(addprefix $(SHARED)/lib,$(addsuffix .so.1,$(CODECS)))
else
CODEC_LINK := $(CODEC_LIBS)
endif
PUBLIC += $(AUDIO_CODECS)
MEDIA_LIBS := $(addprefix $(SHARED)/lib,$(addsuffix .so.1,$(PUBLIC)))
$(SHARED)/libbzip2.so.1: $(patsubst %.c,$(USER_OBJ)/pic/%.o,$(BZ_ALL)) $(SHARED)/libc.so.1 libraries/libbzip2/exports.map $(LIBGCC)
$(SHARED)/liblzma.so.1: $(patsubst %.c,$(USER_OBJ)/pic/%.o,$(XZ_ALL)) $(SHARED)/libc.so.1 libraries/liblzma/exports.map $(LIBGCC)
$(SHARED)/libzstd.so.1: $(patsubst %.c,$(USER_OBJ)/pic/%.o,$(ZS_ALL)) $(SHARED)/libc.so.1 libraries/libzstd/exports.map $(LIBGCC)
$(SHARED)/libbzip2.so.1 $(SHARED)/liblzma.so.1 $(SHARED)/libzstd.so.1: private USER_LDFLAGS += --gc-sections --exclude-libs ALL
PIC := $(USER_OBJ)/pic/libraries
ifeq ($(WINRUN),1)
WIN_MODULES := kernel32 msvcrt user32 gdi32 advapi32 shell32 comdlg32 winmm ws2_32 ddraw zlib1
WIN_LIBS := $(addprefix $(SHARED)/win/lib,$(addsuffix .so.1,$(WIN_MODULES)))
$(PIC)/win/%.o: private USER_CFLAGS += -Ilibraries/libc/standard -Os -mincoming-stack-boundary=2
$(WIN_LIBS): $(SHARED)/win/lib%.so.1: $(PIC)/win/%.o $(SHARED)/libciel.so.1 $(SHARED)/libc.so.1
$(SHARED)/win/libwsock32.so.1: $(PIC)/win/ws2_32.o $(SHARED)/libciel.so.1 $(SHARED)/libc.so.1
WIN_LIBS += $(SHARED)/win/libwsock32.so.1
$(WIN_LIBS): HASH_STYLE := sysv
$(SHARED)/win/libzlib1.so.1: $(SHARED)/libdeflate.so.1
$(addprefix $(SHARED)/win/lib,gdi32.so.1 user32.so.1 ddraw.so.1): $(PIC)/win/raster.o $(USER_OBJ)/pic/resources/font8x16.o
endif
$(SHARED)/libhttp.so.1: $(PIC)/libhttp/client.o $(SHARED)/libtls.so.1 $(SHARED)/libciel.so.1 $(SHARED)/libc.so.1
$(SHARED)/libhttp.so.1 $(SHARED)/libimage.so.1: $(SHARED)/libdeflate.so.1
$(PIC)/libhttp/client.o $(USER_OBJ)/libraries/libhttp/client.o: private USER_CFLAGS += -Os
$(PIC)/libimage/webp_adapter.o: libraries/libimage/compressed.c $(USER_RULES)
	@mkdir -p $(@D)
	$(CC) $(USER_CFLAGS) -fPIC -DWEBP -c $< -o $@
$(PIC)/libimage/webp_adapter.o $(PIC)/libimage/decoders/simplewebp.o: private USER_CFLAGS += -Ilibraries/libc/standard -Os
$(PIC)/libimage/decoders/stb_image.o $(PIC)/libimage/compressed.o \
$(PIC)/media/scratch.o: USER_CFLAGS += -Ilibraries/media/compat -Os
$(PIC)/codecs/%.o: USER_CFLAGS += -Ilibraries/media/compat -Os -U__linux__ -Wno-unused-function
$(PIC)/codecs/flac_scratch.o: libraries/media/scratch.c $(USER_RULES)
	@mkdir -p $(@D)
	$(CC) $(USER_CFLAGS) -fPIC -Ilibraries/media/compat -DSCRATCH_KIB=128 -c $< -o $@
AUDIO_LIBS := $(addprefix $(SHARED)/lib,$(addsuffix .so.1,$(AUDIO_CODECS)))
$(AUDIO_LIBS): $(SHARED)/lib%.so.1: $(PIC)/codecs/%.o $(SHARED)/libmedia.so.1 \
                                        $(SHARED)/libciel.so.1 $(SHARED)/libc.so.1 libraries/codecs/exports.map
$(SHARED)/libflac.so.1: $(PIC)/codecs/flac_scratch.o
$(SHARED)/libcielstb.so.1: $(PIC)/libimage/compressed.o $(PIC)/libimage/decoders/stb_image.o \
                            $(PIC)/media/scratch.o $(SHARED)/libc.so.1
$(SHARED)/libwebp.so.1: $(PIC)/libimage/webp_adapter.o $(PIC)/libimage/decoders/simplewebp.o \
                        $(SHARED)/libc.so.1 libraries/libimage/exports.map
$(SHARED)/libc.so.1: $(addprefix $(PIC)/libc/,$(LIBC_OBJECTS)) $(LIBGCC)
$(SHARED)/libc.so.1: private USER_LDFLAGS += --exclude-libs ALL
$(SHARED)/libciel.so.1: $(PIC)/libciel/arch/$(ARCH)/syscall.o $(PIC)/libciel/arch/$(ARCH)/handlers.o \
                       $(PIC)/libciel/arch/$(ARCH)/session.o $(PIC)/libciel/desktop_client.o \
                       $(PIC)/libciel/paths.o \
                       $(PIC)/libciel/errors.o $(SHARED)/libc.so.1
$(SHARED)/libmedia.so.1: $(PIC)/media/registry.o $(PIC)/media/decoder.o $(PIC)/media/metadata.o \
                         $(PIC)/media/playlist.o $(PIC)/media/index.o $(SHARED)/libciel.so.1 $(SHARED)/libc.so.1
$(SHARED)/libimage.so.1: $(PIC)/libimage/thumbnail.o $(PIC)/libjpeg/jpeg.o \
                         $(USER_OBJ)/pic/third_party/tjpgd/tjpgd.o $(PIC)/libpng/png.o \
                         $(PIC)/libimage/image.o $(SHARED)/libmedia.so.1 $(SHARED)/libciel.so.1 $(SHARED)/libc.so.1
$(PIC)/libimage/image.o: private USER_CFLAGS += -Ilibraries/libc/standard -Os
$(SHARED)/libaudio.so.1: $(PIC)/libaudio/sound.o $(PIC)/libaudio/equalizer.o \
                        $(SHARED)/libmedia.so.1 $(SHARED)/libciel.so.1
$(SHARED)/libfont.so.1: $(addprefix $(PIC)/libfont/,$(FONT_OBJECTS)) $(USER_OBJ)/pic/resources/font8x16.o \
                        $(SHARED)/libciel.so.1 $(SHARED)/libc.so.1 $(LIBGCC)
$(SHARED)/libgfx.so.1: $(addprefix $(PIC)/libgfx/,$(GFX_OBJECTS)) \
                       $(SHARED)/libfont.so.1 $(SHARED)/libciel.so.1 $(SHARED)/libc.so.1 $(LIBGCC)
$(SHARED)/libui.so.1: $(addprefix $(PIC)/libui/,$(UI_OBJECTS)) \
                      $(SHARED)/libgfx.so.1 $(SHARED)/libfont.so.1 $(SHARED)/libciel.so.1 $(SHARED)/libc.so.1 $(LIBGCC)
$(SHARED)/libmidi.so.1: $(addprefix $(PIC)/libmidi/,bank.o midi.o) \
                        $(SHARED)/libciel.so.1 $(SHARED)/libc.so.1 $(LIBGCC)
$(SHARED)/libgameng.so.1: $(addprefix $(PIC)/libgameng/,engine.o gfx.o audio.o cards.o) \
                          $(SHARED)/libui.so.1 $(SHARED)/libgfx.so.1 $(SHARED)/libfont.so.1 \
                          $(SHARED)/libmidi.so.1 $(SHARED)/libciel.so.1 $(SHARED)/libc.so.1 $(LIBGCC)
$(SHARED)/libgl.so.1: $(addprefix $(PIC)/libgl/,math.o context.o raster.o) \
                      $(SHARED)/libmath.so.1 $(SHARED)/libciel.so.1 $(SHARED)/libc.so.1 $(LIBGCC)
$(SHARED)/libarchive.so.1: $(addprefix $(PIC)/archive/,zip.o zip_write.o zip_codec.o tar.o tar_write.o reader.o codecs.o) \
                           $(CODEC_LINK) $(SHARED)/libdeflate.so.1 $(SHARED)/libcrypto.so.1 \
                           $(SHARED)/libciel.so.1 $(SHARED)/libc.so.1 $(LIBGCC)
$(SHARED)/libtext.so.1: $(PIC)/libtext/document.o $(PIC)/libtext/pool.o $(SHARED)/libciel.so.1 $(SHARED)/libc.so.1
$(SHARED)/libxml.so.1: $(PIC)/libxml/xml.o $(SHARED)/libc.so.1
$(SHARED)/libhtml.so.1: $(PIC)/libhtml/html.o $(PIC)/libcss/css.o $(SHARED)/libc.so.1
$(SHARED)/libpdf.so.1: $(addprefix $(PIC)/libpdf/,objects.o render.o) \
                       $(SHARED)/libdeflate.so.1 $(SHARED)/libimage.so.1 $(SHARED)/libc.so.1 $(LIBGCC)
$(SHARED)/liboffice.so.1: $(addprefix $(PIC)/liboffice/,office.o pictures.o) \
                          $(SHARED)/libarchive.so.1 $(SHARED)/libxml.so.1 $(SHARED)/libimage.so.1 $(SHARED)/libc.so.1 $(LIBGCC)
$(SHARED)/libpe32.so.1: $(PIC)/libpe32/pe32.o $(SHARED)/libc.so.1
PKG_PIC := $(addprefix $(PIC)/libpkg/,config.o registry.o install.o)
$(PKG_PIC): private USER_CFLAGS += -Os -Ilibraries/libc/standard -Ilibraries/libpkg -DCIEL_TARGET='"$(ARCH)"'
$(SHARED)/libpkg.so.1: $(PKG_PIC) $(SHARED)/libarchive.so.1 $(HTTP_LINK) \
                       $(SHARED)/libdeflate.so.1 $(SHARED)/libcrypto.so.1 \
                       $(SHARED)/libciel.so.1 $(SHARED)/libc.so.1 $(LIBGCC)
DISKFMT_FAT_PIC := $(USER_OBJ)/pic/apps/diskman/exfat.o $(USER_OBJ)/pic/third_party/fatfs/ff.o $(USER_OBJ)/pic/third_party/fatfs/ffunicode.o
$(DISKFMT_FAT_PIC): private USER_CFLAGS += -DCIEL_FORMATTER -Ithird_party/fatfs -Os -ffunction-sections -fdata-sections
$(USER_OBJ)/pic/apps/installer/setup.o: private USER_CFLAGS += -Os -Ilibraries/libc/standard -ffunction-sections -fdata-sections
$(addprefix $(USER_OBJ)/pic/apps/diskman/,ext2.o fat.o ntfs.o): private USER_CFLAGS += -Os -ffunction-sections -fdata-sections
$(SHARED)/libdiskfmt.so.1: $(addprefix $(USER_OBJ)/pic/apps/diskman/,ext2.o fat.o ntfs.o) $(DISKFMT_FAT_PIC) \
                           $(USER_OBJ)/pic/apps/installer/setup.o $(UI_SHARED) \
                           $(SHARED)/libciel.so.1 $(SHARED)/libc.so.1 $(LIBGCC)
ARCADE_PIC := $(addprefix $(USER_OBJ)/pic/apps/arcade/,arcade.o sound.o effects.o)
$(ARCADE_PIC): private USER_CFLAGS += -Os -Iapps/arcade -Ilibraries/libc/standard -ffunction-sections -fdata-sections
$(SHARED)/libarcade.so.1: $(ARCADE_PIC) $(UI_SHARED) $(SHARED)/libmidi.so.1 \
                          $(SHARED)/libciel.so.1 $(SHARED)/libc.so.1 $(LIBGCC)
$(SHARED)/libfont.so.1 $(SHARED)/libgfx.so.1 $(SHARED)/libui.so.1 $(SHARED)/libmidi.so.1 \
$(SHARED)/libgameng.so.1 $(SHARED)/libgl.so.1 $(SHARED)/libarchive.so.1 $(SHARED)/libpdf.so.1 $(SHARED)/liboffice.so.1 \
$(SHARED)/libpkg.so.1 $(SHARED)/libdiskfmt.so.1 $(SHARED)/libarcade.so.1: \
    private USER_LDFLAGS += --gc-sections --exclude-libs ALL
$(SHARED)/libmath.so.1: $(addprefix $(USER_OBJ)/pic/,$(MATH_OBJECTS))
SDK_NAMES := $(patsubst $(SHARED)/%.so.1,$(USER_LIB)/%.so,$(filter-out $(SHARED)/libc.so.1 $(SHARED)/libciel.so.1,$(MEDIA_LIBS)))
$(SDK_NAMES): $(USER_LIB)/%.so: $(SHARED)/%.so.1 libraries/libraries.mk
	@mkdir -p $(@D)
	printf 'INPUT ( %s )\n' '$(notdir $<)$(if $(filter $<,$(AUDIO_LIBS)), libmedia.so.1)' > $@
$(USER_LIB)/libm.a $(USER_LIB)/libm.so: libraries/libraries.mk
	@mkdir -p $(@D)
	printf 'INPUT ( libmath%s )\n' $(suffix $@) > $@
$(MEDIA_LIBS): HASH_STYLE := sysv
$(SHARED)/libbmp.so.1: $(PIC)/libimage/bmp.o libraries/libimage/exports.map
REGISTRY := $(STAGE)/system/registry/libraries.idx
$(REGISTRY): libraries/media/providers.txt tools/providers.py libraries/libraries.mk $(MEDIA_LIBS)
	@mkdir -p $(@D)
	python3 tools/providers.py $< $@ $(notdir $(MEDIA_LIBS))
