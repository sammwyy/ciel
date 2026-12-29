FatFs R0.16 by ChaN, https://elm-chan.org/fsw/ff/arc/ff16.zip
SHA256: 99f7dc1f7e095356e4a9e3dbe29959090d8b948afe2bbc5441e52fdf4b85449e

Only the core, headers, CP437 and Unicode case conversion are included.
Line endings and trailing whitespace are normalized. Ciel supplies ffconf.h,
the disk callbacks, a directory cursor adapter, and formatter geometry.
For exFAT, FIL tracks ValidDataLength. Reads stop there and the Ciel
adapter returns zeroes for the rest of the logical stream. Writes cannot
skip the initialized prefix; the adapter first zeroes any gap.
