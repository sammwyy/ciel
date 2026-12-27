Monocypher 4.0.3 (CC0-1.0 option, see LICENCE.md).

Source: https://github.com/LoupVaillant/Monocypher/releases/download/4.0.3/monocypher-4.0.3.tar.gz
SHA-256: `8cc9bc341a66249016db9bd70e9142d8d0aef9945973744b1ac05dbc55d8ee66`.

`src/monocypher.{c,h}` and the pure Ed25519 subset of
`src/optional/monocypher-ed25519.{c,h}`, with trailing whitespace removed.
The optional SHA-512, HMAC, HKDF and prehash code is omitted. Ciel supplies
SHA-512 through libcrypto and clears the intermediate hash after reduction.
The linker discards unreferenced primitives, including Monocypher's AEAD.
