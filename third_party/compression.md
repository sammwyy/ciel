Source subsets, built offline. SHA-256 of the upstream distributions:

- [bzip2 1.0.8](https://sourceware.org/pub/bzip2/bzip2-1.0.8.tar.gz)
  `ab5a03176ee106d3f0fa90e381da478ddae405918153cca248e682cd0c4a2269`
  (bzip2/LICENSE). Library only, no stdio.
- [XZ Utils 5.8.2](https://github.com/tukaani-project/xz/releases/download/v5.8.2/xz-5.8.2.tar.xz)
  `890966ec3f5d5cc151077879e157c0593500a522f413ac50ba26d22a9a145214`
  (xz/COPYING.0BSD). liblzma, small CRC tables, LZMA1/2 and HC3 only.
  Local changes: lz_encoder.c reduces the extra sliding buffer reserve
  from 512 to 32 KiB; lz_decoder.c caps allocated history using the
  private allocator's quota. See libraries/liblzma/config.h.
- [Zstandard 1.5.7](https://codeload.github.com/facebook/zstd/tar.gz/refs/tags/v1.5.7)
  `37d7284556b20954e56e1ca85b80226768902e2edabd3b649e9e72c0c9012ee3`
  (zstd/LICENSE, BSD). Single-threaded library with fast encoder,
  no legacy formats, dictionary training or assembly.
