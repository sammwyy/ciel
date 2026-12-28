#pragma once
#include "internal.h"
#include <ciel/crypto.h>
#include <crypto.h>
#include <zip.h>

typedef struct {
    aes256_ctr_t ctr;
    hmac_sha1_t mac;
} zip_aes_t;

int zip_aes_init(zip_aes_t *s, const char *password, uint8_t header[18], int writing);
int zip_codec(codec_stream_t io, int method, int writing, uint32_t size, int eos);
int zip_version(int method);
