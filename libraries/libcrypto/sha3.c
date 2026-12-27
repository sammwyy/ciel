#include <ciel/crypto.h>
#include <ciel/errors.h>
#include <mbedtls/sha3.h>

int ciel_sha3(const void *data, size_t length, void *out, size_t out_len)
{
    if ((!data && length) || !out)
        return CIEL_ERR_INVALID;
    mbedtls_sha3_id id;
    switch (out_len) {
    case 28: id = MBEDTLS_SHA3_224; break;
    case 32: id = MBEDTLS_SHA3_256; break;
    case 48: id = MBEDTLS_SHA3_384; break;
    case 64: id = MBEDTLS_SHA3_512; break;
    default: return CIEL_ERR_INVALID;
    }
    return mbedtls_sha3(id, data, length, out, out_len) ? CIEL_ERR_IO : 0;
}
