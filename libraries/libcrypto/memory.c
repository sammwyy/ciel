#include <ciel/crypto.h>

void ciel_secret_clear(void *data, size_t length)
{
    volatile uint8_t *p = data;
    while (length--)
        *p++ = 0;
}

int ciel_crypto_equal(const void *a, const void *b, size_t length)
{
    const volatile uint8_t *x = a, *y = b;
    unsigned difference = 0;
    for (size_t i = 0; i < length; i++)
        difference |= x[i] ^ y[i];
    return difference == 0;
}
