#include <bearssl.h>
#include <cpuid.h>
#include <ciel/crypto.h>

unsigned ciel_crypto_features(void)
{
    static unsigned cached;
    if (!cached) {
        unsigned a, b, c, d;
        unsigned flags = 0;
        if (__get_cpuid(1, &a, &b, &c, &d) &&
            (d & bit_SSE) && (d & bit_SSE2) && (d & bit_FXSAVE)) {
            if (br_aes_x86ni_ctr_get_vtable())
                flags |= CIEL_CRYPTO_AESNI;
            if (br_ghash_pclmul_get())
                flags |= CIEL_CRYPTO_PCLMUL;
            if ((c & bit_SSSE3) && (c & bit_SSE4_1) &&
                __get_cpuid_count(7, 0, &a, &b, &c, &d) && (b & bit_SHA))
                flags |= CIEL_CRYPTO_SHANI;
        }
        cached = flags + 1;
    }
    return cached - 1;
}
