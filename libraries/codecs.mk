# Build the same providers for host interoperability tests and the SDK.
CODECS := bzip2 lzma zstd
CODEC_INCLUDES := $(addprefix -Ilibraries/lib,$(addsuffix /include,$(CODECS)))
BZ_SRC := $(wildcard third_party/bzip2/*.c)
XZ_SRC := $(wildcard third_party/xz/liblzma/*/*.c)
ZS_SRC := $(sort $(wildcard third_party/zstd/*/*.c))
BZ_FLAGS := -DBZ_NO_STDIO -Wno-implicit-fallthrough -Wno-unused-parameter -Wno-unused-but-set-variable
XZ_FLAGS := -DHAVE_CONFIG_H -Ilibraries/liblzma -Ithird_party/xz/common \
    $(addprefix -Ithird_party/xz/liblzma/,api common check lz rangecoder lzma delta simple)
ZS_FLAGS := -DDYNAMIC_BMI2=0 -DZSTD_DISABLE_ASM -DZSTD_LEGACY_SUPPORT=0 -DZSTD_TRACE=0 \
    -DXXH_NAMESPACE=ZSTD_ -DHUF_FORCE_DECOMPRESS_X1 -DZSTD_FORCE_DECOMPRESS_SEQUENCES_SHORT \
    -DZSTD_NO_INLINE -DZSTD_STRIP_ERROR_STRINGS -DZSTD_EXCLUDE_DFAST_BLOCK_COMPRESSOR \
    -DZSTD_EXCLUDE_GREEDY_BLOCK_COMPRESSOR -DZSTD_EXCLUDE_LAZY_BLOCK_COMPRESSOR -DZSTD_EXCLUDE_LAZY2_BLOCK_COMPRESSOR \
    -DZSTD_EXCLUDE_BTLAZY2_BLOCK_COMPRESSOR -DZSTD_EXCLUDE_BTOPT_BLOCK_COMPRESSOR \
    -DZSTD_EXCLUDE_BTULTRA_BLOCK_COMPRESSOR
CODEC_FLAGS := -Os -DNDEBUG -ffunction-sections -fdata-sections
CODEC_SRC := $(foreach c,$(CODECS),libraries/lib$(c)/$(c).c)
BZ_ALL := $(BZ_SRC) libraries/libbzip2/bzip2.c
XZ_ALL := $(XZ_SRC) libraries/liblzma/lzma.c
ZS_ALL := $(ZS_SRC) libraries/libzstd/zstd.c
CODEC_OBJ := $(patsubst %.c,$(USER_OBJ)/%.o,$(BZ_SRC) $(XZ_SRC) $(ZS_SRC) $(CODEC_SRC))
CODEC_PIC := $(CODEC_OBJ:$(USER_OBJ)/%=$(USER_OBJ)/pic/%)
$(CODEC_OBJ) $(CODEC_PIC): private USER_CFLAGS += $(CODEC_FLAGS) $(CODEC_LIBC)
$(USER_OBJ)/third_party/bzip2/%.o $(USER_OBJ)/libraries/libbzip2/bzip2.o \
$(USER_OBJ)/pic/third_party/bzip2/%.o $(USER_OBJ)/pic/libraries/libbzip2/bzip2.o: private USER_CFLAGS += $(BZ_FLAGS)
$(USER_OBJ)/third_party/xz/%.o $(USER_OBJ)/pic/third_party/xz/%.o: private USER_CFLAGS := $(XZ_FLAGS) $(USER_CFLAGS)
$(USER_OBJ)/third_party/zstd/%.o $(USER_OBJ)/pic/third_party/zstd/%.o: private USER_CFLAGS += $(ZS_FLAGS)

# Keep provider APIs private and discard unreachable code even for SDK clients
# that link without --gc-sections.
$(USER_OBJ)/bzip2.o: $(patsubst %.c,$(USER_OBJ)/%.o,$(BZ_ALL))
$(USER_OBJ)/lzma.o: $(patsubst %.c,$(USER_OBJ)/%.o,$(XZ_ALL))
$(USER_OBJ)/zstd.o: $(patsubst %.c,$(USER_OBJ)/%.o,$(ZS_ALL))
$(USER_OBJ)/lzma.o: private EXTRA_API := xz_compress xz_decompress
$(addprefix $(USER_OBJ)/,$(addsuffix .o,$(CODECS))): $(USER_OBJ)/%.o:
	$(LD) $(USER_LDFLAGS) -r --gc-sections $(addprefix -u,$*_compress $*_decompress $(EXTRA_API)) -o $@.tmp $^
	$(OBJCOPY) --strip-unneeded $(addprefix -G ,$*_compress $*_decompress $(EXTRA_API)) $@.tmp $@
	$(RM) $@.tmp
CODEC_LIBS := $(addprefix $(USER_LIB)/lib,$(addsuffix .a,$(CODECS)))
$(CODEC_LIBS): $(USER_LIB)/lib%.a: $(USER_OBJ)/%.o
