The double-precision routines in `math/` are from musl 1.2.5, `src/math/`
and `src/internal/libm.h`. See `COPYRIGHT` and individual files for terms.
Source: https://musl.libc.org/releases/musl-1.2.5.tar.gz
SHA-256: `a9a118bbe84d8764da0ea0d28b3ab3fae8477fc7e4085d90102b8596fc7c75e4`.
The build supplies Ciel headers, not musl's system ABI or Linux interfaces.

The same release supplies `src/setjmp/i386/{setjmp,longjmp}.s`, the UTC
calendar helpers in `src/time/` and `src/internal/floatscan.c`. The scanner
uses Ciel's string cursor in place of musl FILE and private x87 helpers
(including the i386 `fmodl.c` remainder loop) in `libraries/libc/math_port/`.
