# Ciel libcrypto

`libcrypto.a` is a Ciel static library, not OpenSSL's ABI. It packages
the portable primitives from [BearSSL](../../third_party/bearssl/README.md)
([MIT license](../../third_party/bearssl/LICENSE.txt)) with a Ciel system
seeder and [public helpers](include/ciel/crypto.h). The vendored sources
are unchanged. The SDK builds the library without the TLS engine or roots.

```c
#include <ciel/crypto.h>

int main(void)
{
    uint8_t key[32], tag[32];
    if (ciel_random_bytes(key, sizeof(key)))
        return 1;
    int status = ciel_hmac_sha256(key, sizeof(key), "example", 7, tag);
    ciel_secret_clear(key, sizeof(key));
    return status ? 2 : 0;
}
```

```sh
make sdk
sdk/i686-ciel-gcc example.c -o example.elf -lcrypto
```

Random and hash functions return zero on success and a negative Ciel
error on failure. Check the result before consuming the output.

- `ciel_random_bytes(out, n)` fills the entire buffer or leaves it untouched.
  A zero-length call succeeds without querying hardware.
- `ciel_random_uniform(upper, &value)` samples `[0, upper)` by rejection
  rather than biased modulo reduction. A zero bound is invalid.
- `ciel_sha256(data, n, digest)` and `ciel_hmac_sha256(key, key_bytes, data, n, tag)`
  write 32 bytes. An empty message is allowed; HMAC requires a nonempty key.
  For incremental hashing use the BearSSL contexts in `<bearssl.h>`.
- `ciel_crypto_equal(a, b, n)` reads all `n` bytes of both buffers and returns
  one on equality, zero on mismatch. Use a fixed public length for tags.
- `ciel_secret_clear(data, n)` overwrites the specified buffer using volatile
  writes. It cannot remove copies elsewhere, including registers or saved VM state.

## Randomness and errors

The kernel's nonblocking `ciel_device_entropy(seed)` returns one 32-byte
seed. It tries RDSEED, then RDRAND if needed, and independently samples
VirtIO-RNG. SHA-256 combines the two fixed-size slots, clearing unavailable
inputs. At least one full sample is required. A block of identical 32-bit
words is rejected. This catches stuck devices, not arbitrary bad generators;
the CPU and hypervisor must be trustworthy.

Each random call starts a local BearSSL HMAC_DRBG with SHA-256 and a fresh
seed, then clears the context. Prefer one buffer request to a loop of
single-byte calls. TLS uses the same seed acquisition through BearSSL's
`br_prng_seeder_system` callback. No time, PID or fixed seed fallback exists.

`libcrypto` retries `CIEL_AGAIN` with bounded sleeps (1 to 32 ms). It returns
`CIEL_ERR_TIMEOUT` if still pending, `CIEL_ERR_UNSUPPORTED` if no source
exists, or `CIEL_ERR_IO` if a device fails and no other source succeeds.
Hashing and HMAC with a supplied key work independently of hardware entropy.
