#!/usr/bin/env python3
"""Build ncurses in an isolated tree using Ciel headers and the host tic."""
import os
from pathlib import Path
import subprocess

from source_port import source_port


def compile_ncurses(root, tests, cc):
    build = subprocess.check_output(["./config.guess"], cwd=root, text=True).strip()
    env = {**os.environ, "CIEL_BUILD": str(root.parent.parent)}
    subprocess.run(["./configure", "--host=i686-pc-none", "--build=" + build,
                    "--without-progs", "--without-tests", "--without-cxx", "--without-ada",
                    "--without-manpages", "--without-debug", "--without-shared", "--disable-widec",
                    "--with-default-terminfo-dir=/tests", "--with-terminfo-dirs=/tests",
                    "--without-pthread", "--disable-stripping", "--with-build-cc=gcc",
                    "--without-gpm", "--without-sysmouse", "--without-dlsym", "--disable-big-core",
                    "--disable-rpath", "CC=" + str(Path("sdk/i686-ciel-gcc").resolve()),
                    "CFLAGS=-Os -fdata-sections -ffunction-sections"], cwd=root, env=env, check=True)
    subprocess.run(["make", "-sj8", "libs"], cwd=root, env=env, check=True)
    subprocess.run(["tic", "-o", tests, "sdk/ciel.terminfo"], check=True)
    probe = root / "probe.c"
    probe.write_text(r"""
#include <curses.h>
#include <stdlib.h>
#include <string.h>

int main(void)
{
    if (!getenv("TERM") || strcmp(getenv("TERM"), "ciel"))
        return 1;
    if (!newterm(NULL, stdout, stdin))
        return 2;
    if (cbreak() || noecho() || !has_colors() || start_color() || COLORS != 16 ||
        init_pair(1, COLOR_RED, COLOR_BLACK) || attron(COLOR_PAIR(1)) ||
        mvaddstr(1, 1, "first") || mvaddstr(2, 1, "second") || refresh() ||
        scrollok(stdscr, TRUE) || setscrreg(1, 4) || scroll(stdscr) || refresh() ||
        (mvinch(1, 1) & A_CHARTEXT) != 's')
        return 3;
    if (ungetch('x') == ERR || getch() != 'x' || endwin() == ERR)
        return 4;
    return 0;
}
""")
    cc("-Os", "-ffunction-sections", "-Wl,--gc-sections", "-I" + str(root / "include"),
       probe, root / "lib/libncurses.a", "-o", tests / "curses.elf")


if __name__ == "__main__":
    digest = "136d91bc269a9a5785e5f9e980bc76ab57428f604ce3e5a5a90cebc767971cc6"
    with source_port("ncurses-6.5", digest, compile_ncurses) as vm:
        vm.run_program("curses")
        vm.line("desktop")
        assert vm.wait_for_serial("desktop starting"), vm.serial()
        start = len(vm.serial())
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("[page] shell.elf", start=start), vm.serial()[start:]
        vm.run_program("curses")
        print("ncurses 6.5 and Ciel terminfo on console and PTY: OK")
