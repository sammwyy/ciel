# Test medium only.
RAW_PROBES := fault badptr fpu io df textwrite
PROBES := $(RAW_PROBES) fdtest documents identity ipcprobe spin spawn spawn_badarg multi gui_security \
          surfaceprobe displayprobe actionsprobe stream libprobe libtamper chainprobe \
          chainopen chainclose tlsprobe gdprobe gd_consumer_probe versionprobe \
          versionopen largeprobe bundleprobe profileprobe manylibs mediaprobe formats livebytes activation sessionprobe \
          watchprobe httpprobe preferences diskprobe desktoplinks trayprobe
$(TEST_STAGE)/httpprobe.elf: $(HTTP_LINK)
$(TEST_STAGE)/documents.elf: $(USER_LIB)/libtext.a
$(TEST_STAGE)/formats.elf: $(SHARED)/libmedia.so.1
$(TEST_STAGE)/mediaprobe.elf: $(SHARED)/libimage.so.1 $(SHARED)/libaudio.so.1 \
                             $(SHARED)/libmedia.so.1 $(SHARED)/libbmp.so.1
MEDIA_FIXTURES := $(addprefix $(TEST_STAGE)/,dot.png dot.jpg dot.webp tone.ogg tone.mp3 tone.flac)
$(MEDIA_FIXTURES): $(TEST_STAGE)/%: tests/media/%
	@mkdir -p $(@D)
	cp $< $@
TAGGED := $(addprefix $(TEST_STAGE)/tagged-,mp3.bin flac.bin ogg.bin)
$(TAGGED): $(TEST_STAGE)/tagged-%.bin: tests/media/tone.%
TAGGED += $(TEST_STAGE)/tagged-wav.bin
$(TEST_STAGE)/tagged-wav.bin: $(STAGE)/apps/media_player.app/assets/demo.wav
$(TAGGED): apps/media_player/cover.jpg tests/media/tagged.py
	@mkdir -p $(@D)
	python3 tests/media/tagged.py $(filter %.mp3 %.flac %.ogg %.wav,$^) apps/media_player/cover.jpg $@
MEDIA_FIXTURES += $(TAGGED)
MEDIA_FIXTURES += $(TEST_STAGE)/rows.png
OFFICE_FIXTURES := $(addprefix $(TEST_LIB)/,notes.docx notes.odt)
MEDIA_FIXTURES += $(OFFICE_FIXTURES)
$(OFFICE_FIXTURES): tests/media/office.py tests/media/dot.png
	@mkdir -p $(@D)
	python3 $< $@
$(TEST_STAGE)/rows.png: tests/media/rows.py
	@mkdir -p $(@D)
	python3 $< $@
PROBE_ELFS := $(addprefix $(TEST_STAGE)/,$(addsuffix .elf,$(PROBES)))
SDK_PROBES := $(TEST_STAGE)/mathprobe.elf $(TEST_STAGE)/staticmath.elf
$(SDK_PROBES): tests/userspace/mathprobe.c sdk/i686-ciel-gcc $(USER_LIB)/libdl.a \
               $(USER_LIB)/libmath.a $(USER_LIB)/libmath.so $(USER_LIB)/libm.so \
               $(SHARED)/libmath.so.1 $(STATIC_SCRIPT) $(STATIC_LIBS) $(CRT)
	@mkdir -p $(@D)
	CIEL_BUILD=$(abspath $(BUILD)) sdk/i686-ciel-gcc $< -o $@ -ldl $(if $(findstring staticmath,$@),-static -lmath,-lm)

RUNTIME_PROBES := $(TEST_STAGE)/heaptest.elf $(TEST_STAGE)/runtime.elf
RUNTIME_PROBES += $(TEST_STAGE)/threads.elf $(TEST_STAGE)/sockets.elf
RUNTIME_PROBES += $(TEST_STAGE)/signals.elf
RUNTIME_PROBES += $(TEST_STAGE)/ranges.elf $(TEST_STAGE)/views.elf
ifeq ($(ZRAM),1)
RUNTIME_PROBES += $(TEST_STAGE)/compression.elf
endif
$(RUNTIME_PROBES): $(TEST_STAGE)/%.elf: tests/userspace/%.c sdk/i686-ciel-gcc $(STATIC_SCRIPT) $(STATIC_LIBS) $(CRT)
	@mkdir -p $(@D)
	CIEL_BUILD=$(abspath $(BUILD)) sdk/i686-ciel-gcc $< -O2 -Wall -Werror $(if $(findstring threads,$@),-pthread) -o $@
SDK_PROBES += $(RUNTIME_PROBES)

SDK_PROBES += $(TEST_STAGE)/archives.elf $(TEST_STAGE)/imgcodecs.elf $(TEST_STAGE)/datalibs.elf
$(TEST_STAGE)/archives.elf: tests/userspace/archives.c sdk/i686-ciel-gcc $(PACK_LIBS) $(CODEC_LINK) $(STATIC_LIBS) $(CRT)
	@mkdir -p $(@D)
	CIEL_BUILD=$(abspath $(BUILD)) sdk/i686-ciel-gcc $< -Os -Wall -Werror -o $@ -lzip -ltar -lbzip2 -llzma -lzstd -ldeflate -lcrypto
$(TEST_STAGE)/imgcodecs.elf: tests/userspace/imgcodecs.c sdk/i686-ciel-gcc \
                             $(USER_LIB)/libpng.a $(USER_LIB)/libjpeg.a $(USER_LIB)/libdeflate.a $(STATIC_LIBS) $(CRT)
	@mkdir -p $(@D)
	CIEL_BUILD=$(abspath $(BUILD)) sdk/i686-ciel-gcc -static $< -Os -Wall -Werror -o $@ -lpng -ljpeg -ldeflate
$(TEST_STAGE)/datalibs.elf: tests/userspace/datalibs.c sdk/i686-ciel-gcc \
                            $(DATA_LIBS) $(USER_LIB)/libfont.a $(STATIC_LIBS) $(CRT)
	@mkdir -p $(@D)
	CIEL_BUILD=$(abspath $(BUILD)) sdk/i686-ciel-gcc -static $< -Os -Wall -Werror -o $@ -lini -ljson -lxml -lfont
PACK_FIXTURES := $(TEST_LIB)/pack.zip $(TEST_LIB)/pack.tgz
MEDIA_FIXTURES += $(PACK_FIXTURES)
$(PACK_FIXTURES): tests/media/archives.py
	@mkdir -p $(@D)
	python3 $< $@

ifeq ($(UNICODE_PROBE),1)
SDK_PROBES += $(TEST_STAGE)/unicode.elf
$(TEST_STAGE)/unicode.elf: tests/userspace/unicode.c $(BUILD)/sysroot/usr/lib/libunicode.a
	@mkdir -p $(@D)
	CIEL_BUILD=$(abspath $(BUILD)) sdk/i686-ciel-gcc -static -Os $< -lunicode -o $@
endif

ifeq ($(CXX_PROBE),1)
SDK_PROBES += $(TEST_STAGE)/except.elf
$(TEST_STAGE)/except.elf: tests/userspace/except.cpp $(BUILD)/sysroot/usr/lib/libcielcxx.a
	@mkdir -p $(@D)
	CIEL_BUILD=$(abspath $(BUILD)) sdk/i686-ciel-clang++ -Os $< -o $@
endif

LIFECYCLE_PROBES := $(TEST_STAGE)/lifecycle.elf $(TEST_STAGE)/staticlife.elf
$(LIFECYCLE_PROBES): tests/userspace/lifecycle.c sdk/i686-ciel-gcc
	@mkdir -p $(@D)
	CIEL_BUILD=$(abspath $(BUILD)) sdk/i686-ciel-gcc $< -Os -Wl,--gc-sections \
		$(if $(findstring staticlife,$@),-static) -lm -o $@
SDK_PROBES += $(LIFECYCLE_PROBES)

DIRECT_PROBES := $(addprefix $(TEST_STAGE)/direct_,$(addsuffix .elf,$(AUDIO_CODECS)))
SDK_PROBES += $(DIRECT_PROBES) $(TEST_STAGE)/cryptoprobe.elf
$(TEST_STAGE)/sharedcrypto.elf: tests/userspace/cryptoprobe.c sdk/i686-ciel-gcc $(USER_LIB)/libcrypto.so \
        $(SHARED)/libcrypto.so.1 $(USER_SCRIPT) $(STATIC_LIBS) $(CRT)
	@mkdir -p $(@D)
	CIEL_BUILD=$(abspath $(BUILD)) sdk/i686-ciel-gcc $< -DSHARED_CRYPTO -o $@ -lcrypto
SDK_PROBES += $(TEST_STAGE)/sharedcrypto.elf
$(TEST_STAGE)/cryptoprobe.elf: tests/userspace/cryptoprobe.c sdk/i686-ciel-gcc $(USER_LIB)/libcrypto.a \
        libraries/libcrypto/include/ciel/crypto.h $(STATIC_SCRIPT) $(STATIC_LIBS) $(CRT)
	@mkdir -p $(@D)
	CIEL_BUILD=$(abspath $(BUILD)) sdk/i686-ciel-gcc $< -o $@ -static -lcrypto

$(DIRECT_PROBES): $(TEST_STAGE)/direct_%.elf: tests/userspace/directcodec.c $(USER_LIB)/lib%.so \
        sdk/i686-ciel-gcc libraries/media/include/ciel/decoder.h $(USER_SCRIPT) $(STATIC_LIBS) $(CRT)
	@mkdir -p $(@D)
	CIEL_BUILD=$(abspath $(BUILD)) sdk/i686-ciel-gcc $< -DCODEC_HEADER='<$*.h>' -DCODEC=ciel_$*_decoder -o $@ -l$*

# Loader fixtures cover both hash formats, transitive dependencies, TLS
# models, symbol versions and an object larger than the page cache.
FIXTURES := state chain tls rt gd consumer versioned versionconsumer large
PROBE_LIBS := $(addprefix $(TEST_LIB)/libciel,$(addsuffix .so,$(FIXTURES)))
FIXTURE_OBJ := $(USER_OBJ)/pic/tests/userspace/lib
MANY_LIBS := $(addprefix $(TEST_LIB)/libtiny,$(addsuffix .so.1,0 1 2 3 4 5 6 7 8 9 a b c d))
PROBE_LIBS += $(MANY_LIBS) $(TEST_LIB)/red/libprivate.so $(TEST_LIB)/blue/libprivate.so
$(MANY_LIBS) $(TEST_LIB)/red/libprivate.so: $(FIXTURE_OBJ)/state.o
$(TEST_LIB)/blue/libprivate.so: $(FIXTURE_OBJ)/tls.o

$(FIXTURE_OBJ)/tls.o: USER_CFLAGS += -ftls-model=initial-exec
$(TEST_LIB)/libcielstate.so: $(FIXTURE_OBJ)/state.o
$(TEST_LIB)/libcielchain.so: private HASH_STYLE := sysv
$(TEST_LIB)/libcielchain.so: $(FIXTURE_OBJ)/chain.o $(TEST_LIB)/libcielstate.so
$(TEST_LIB)/libcieltls.so: $(FIXTURE_OBJ)/tls.o
$(TEST_LIB)/libcielrt.so: $(PIC)/libc/tls.o
$(TEST_LIB)/libcielgd.so: $(FIXTURE_OBJ)/gd.o $(TEST_LIB)/libcielrt.so
$(TEST_LIB)/libcielconsumer.so: $(FIXTURE_OBJ)/gd_consumer.o \
                             $(TEST_LIB)/libcielgd.so $(TEST_LIB)/libcielrt.so
$(TEST_LIB)/libcielversioned.so: $(FIXTURE_OBJ)/versioned.o tests/userspace/lib/versioned.map
$(TEST_LIB)/libcielversionconsumer.so: $(FIXTURE_OBJ)/version_consumer.o \
                                    $(TEST_LIB)/libcielversioned.so
$(TEST_LIB)/libciellarge.so: $(FIXTURE_OBJ)/large.o

$(TEST_STAGE)/chainprobe.elf: $(TEST_LIB)/libcielchain.so
$(TEST_STAGE)/versionprobe.elf: $(TEST_LIB)/libcielversioned.so
