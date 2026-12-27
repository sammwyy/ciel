Upstream: https://www.bearssl.org/git/BearSSL
Revision: 7bea48e5e850ab4cafbe68d3765cdaba13a86d6f

See `LICENSE.txt` (MIT). Ciel adds the opt-in `CIEL_SHA_DISPATCH` hook
in `src/hash/sha2small.c` and checks XMM prerequisites explicitly in
`src/hash/ghash_pclmul.c` and `src/symcipher/aes_x86ni.c` for guests
with masked CPU features. The seeder and build flags live outside this tree.
