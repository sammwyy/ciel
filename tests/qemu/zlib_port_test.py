#!/usr/bin/env python3
"""Optional source-port test. Use a local upstream tarball, never the network."""

from source_port import source_port


def compile_zlib(src, tests, cc):
    cc("-O2", "-DHAVE_UNISTD_H", "-I", src, *sorted(src.glob("*.c")),
       src / "test/example.c", "-o", tests / "zlib.elf")


def main():
    digest = "9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23"
    with source_port("zlib-1.3.1", digest, compile_zlib) as vm:
        vm.run_program("zlib")
        print("Unmodified zlib 1.3.1 example on Pentium, 8 MiB: OK")


if __name__ == "__main__":
    main()
