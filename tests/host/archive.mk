.DEFAULT_GOAL := host-archive
USER_OBJ := build/tests/archive
USER_LIB := $(USER_OBJ)
OBJCOPY := objcopy
USER_CFLAGS := -Wall -Wextra -Werror -Os -ffunction-sections -fdata-sections \
    -Ilibraries/libdeflate/include -Isdk/include/uapi -Ilibraries/archive/include \
    -Ilibraries/libcrypto/include -Ilibraries/libciel/include -idirafter libraries/libc/include \
    -Ithird_party/bearssl/inc -Ithird_party/bearssl/src -DBR_AES_X86NI=1
include libraries/codecs.mk
USER_CFLAGS += $(CODEC_INCLUDES)
HOST_SRC := $(wildcard libraries/archive/*.c) libraries/libdeflate/deflate.c \
    $(addprefix libraries/libcrypto/,ctr.c kdf.c memory.c random.c) \
    $(addprefix third_party/bearssl/src/,rand/hmac_drbg.c mac/hmac.c hash/sha1.c hash/sha2small.c \
        codec/enc32be.c codec/dec32be.c symcipher/aes_ct.c symcipher/aes_ct_enc.c \
        symcipher/aes_ct_ctr.c symcipher/aes_x86ni.c symcipher/aes_x86ni_ctr.c)
host-archive: $(USER_OBJ)/formats.a
$(USER_OBJ)/formats.a: $(patsubst %.c,$(USER_OBJ)/%.o,$(HOST_SRC)) $(addprefix $(USER_OBJ)/,$(addsuffix .o,$(CODECS)))
	$(AR) rcs $@ $^
$(USER_OBJ)/%.o: %.c libraries/codecs.mk tests/host/archive.mk
	@mkdir -p $(@D)
	$(CC) $(USER_CFLAGS) -MMD -MP -c $< -o $@
-include $(shell test ! -d $(USER_OBJ) || find $(USER_OBJ) -name '*.d')
