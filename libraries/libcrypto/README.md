# Ciel libcrypto

`libcrypto.so.1` and `libcrypto.a` implement Ciel's API, not OpenSSL's ABI.
They package primitives from [BearSSL](../../third_party/bearssl/README.md)
([MIT license](../../third_party/bearssl/LICENSE.txt)) with a Ciel system
seeder and [public helpers](include/ciel/crypto.h). `-lcrypto` uses the
shared library without the TLS engine or roots. `-static -lcrypto` also
provides the raw BearSSL interfaces. Do not rely on `br_*` exports from
the shared object. For CPU dispatch see [hardware](../../docs/hardware.md#cpu-and-platform).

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
- `ciel_sha384` and `ciel_sha512` write 48 and 64 bytes respectively.
  For incremental SHA-2 use `ciel_hash_init(&ctx, bits)` with 256, 384 or 512,
  `ciel_hash_update(&ctx, data, n)` and `ciel_hash_finish(&ctx, out, capacity)`.
  A `ciel_hash_t` can be copied before finishing; success clears that copy.
- `ciel_sha3(data, n, out, bytes)` selects SHA3-224, -256, -384 or -512
  with 28, 32, 48 or 64 bytes. This is FIPS 202, not legacy Keccak.
- `ciel_blake2b(data, n, key, key_bytes, out, bytes)` uses a 1..64 byte
  digest and an optional 1..64 byte key. Pass NULL, 0 for ordinary hashes.
  The digest size is a parameter, not truncation of BLAKE2b-512.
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

When neither fast source provides a seed, a compatible TPM 2.0 FIFO or CRB
can supply it. The BSP keeps a SHA-256 HMAC_DRBG in RAM, initialized on
first use. It requires a fresh seed before exceeding 64 KiB per seed.
No generator state is written to disk. There is no time, PID or fixed
seed fallback. Do not clone a running VM and assume its generator state
is independent: Ciel has no VM generation-ID notification yet.

`<sys/random.h>` exposes `getrandom(buf, len, flags)` through libciel.
Use flags 0 or `GRND_NONBLOCK`. The result is a byte count (up to 256)
or a negative Ciel status, **not** Linux `errno`. `/dev/urandom` is
a read-only stream, not a seekable file. Reads can be short (at most
1024 bytes) and fail if the generator lacks a required seed.

`ciel_random_bytes` handles small requests directly and larger ones with
a temporary HMAC_DRBG seeded from the kernel. Both TLS clients use this
kernel generator. The raw seed syscall remains available for diagnostics.

Blocking `getrandom` retries `CIEL_AGAIN` with bounded sleeps (1 to 32 ms). It returns
`CIEL_ERR_TIMEOUT` if still pending, `CIEL_ERR_UNSUPPORTED` if no source
exists, or `CIEL_ERR_IO` if a device fails and no other source succeeds.
Hashing and HMAC with a supplied key work independently of hardware entropy.

## Derivation and records

- `ciel_argon2id(password, length, salt, salt_len, kib, passes, lanes,
  work, work_len, out)` returns 32 bytes using Argon2id v1.3. Supply at
  least `kib * 1024` separate, 8-byte aligned writable bytes, at least
  `8 * lanes` KiB and one pass. Use a fresh 16-byte salt (minimum 8).
  Workers run serially; the lane count still affects the result. The
  implementation clears used blocks. Cap untrusted costs before calling.
  The SDK does not choose a password-storage profile: the small test
  vectors and the 256 KiB process arena are not recommended password
  costs. Do not silently reduce stored parameters when RAM is scarce.
- `ciel_hkdf_sha256` implements RFC 5869 extract and expand, with optional
  salt and context information. Request 1 through 8160 bytes. Use it for
  high-entropy input, not directly for passwords.
- `ciel_pbkdf2_sha256` implements RFC 8018 including multiple output blocks.
  Use a unique random salt, a calibrated nonzero iteration count and a
  nonempty output. Bound the cost of untrusted parameters before calling.
  Both KDFs require output storage separate from their inputs.
- `ciel_aead_seal` and `ciel_aead_open` operate in place with
  `CIEL_AES_256_GCM` or `CIEL_CHACHA20_POLY1305` (32-byte key), or
  `CIEL_AES_128_GCM` (16-byte key). Use a unique 12-byte nonce per key,
  optional authenticated data and a separate
  16-byte tag. The application owns nonce allocation and persistence.
  Do not share the working buffer while opening. Only consume it on success;
  authentication failure clears it and returns `CIEL_ERR_ACCESS`.

## Signatures and key agreement

Use independent random 32-byte seeds for `ciel_ed25519_public` and
`ciel_ed25519_sign`, and private keys for `ciel_x25519_public` and
`ciel_x25519`. Keep outputs separate from inputs and erase secrets after
use. The Ed25519 API takes a seed, not a caller-assembled key pair.
`ciel_ed25519_verify` checks a 64-byte pure Ed25519 signature against a
trusted public key, rejecting noncanonical and small-order point encodings.
`ciel_x25519` returns `CIEL_ERR_ACCESS` on an all-zero result. Authenticate
the peer and pass the raw secret to a KDF binding both keys and the protocol.

These operations and Argon2id/BLAKE2b use [Monocypher](../../third_party/monocypher/),
with Ed25519 encoding checks from libsodium and the existing SHA-512 backend.
SHA-3 uses the Mbed TLS implementation in both profiles, without linking TLS.

## TPM key storage

`ciel_tpm_seal(auth, key, &blob)` wraps a 32-byte key in an opaque
`ciel_sealed_key_t`. Store that blob as ordinary bytes. To recover the key,
call `ciel_tpm_unseal(auth, &blob, key)` with the same TPM and an independent
32-byte random authorization kept separately. A password is not appropriate:
the sealed object uses `noDA`, without TPM dictionary-attack counters.

The driver recreates a transient P-256 storage parent under an owner hierarchy
with empty owner authorization. It does not take ownership, write TPM NV,
evict existing persistent objects or clear a device. Clearing the TPM or
losing the authorization can make recovery impossible. This is not PCR-bound
boot attestation or a non-exportable signing key. Password sessions assume a
trusted TPM bus and hypervisor: parameters are **not encrypted in transit**.
Do not use this interface against an observer of that bus. Unsupported
hardware returns an error, never a software replacement for a protected key.

For a new PCR-bound object use `ciel_tpm_seal_pcr(auth, key, &blob, mask)`
and `ciel_tpm_unseal_pcr(auth, &blob, key, mask)`. Store the nonzero mask
alongside the blob: bit N selects PCR N (0..23) in the SHA-256 bank.
The TPM evaluates PolicyPCR against current measurements and requires
PolicyAuthValue as well. A password session cannot open this object.
Changing the selection, firmware, boot measurements or TPM may permanently
prevent recovery. Keep an independent recovery path. This does not measure
Ciel at boot or establish that firmware measured a particular component.

The PCR API uses a fresh P-256 salted session, SHA-256 HMACs, and TPM
parameter encryption (`TPM_ALG_XOR` with KDFa) for Create's sensitive
input and Unseal's output. A response is authenticated before disclosing
the key. Session salt requires CPU or trusted VirtIO entropy, independent
of the TPM bus; there is no automatic downgrade. This protects against
passive bus observation, not active replacement of the unpinned storage
parent or a hostile hypervisor. Use independent entropy for key and auth
generation as well. Tested with disposable swtpm FIFO and CRB devices.
