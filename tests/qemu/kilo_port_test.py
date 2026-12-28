"""Build stock antirez/kilo, edit twice and check the persisted bytes."""
import time

from source_port import source_port


def compile_editor(root, tests, cc):
    cc("-Os", "-Wl,--gc-sections", root / "kilo.c", "-o", tests / "kilo.elf")
    check = root / "check.c"
    check.write_text(r"""
#include <stdio.h>
#include <string.h>
#include <termios.h>

int main(void)
{
    struct termios mode;
    char buf[32];
    FILE *f = fopen("/tmp/example.txt", "r");
    if (!f || !fgets(buf, sizeof(buf), f) || strcmp(buf, "pty hello world\n") ||
        fgetc(f) != EOF || fclose(f))
        return 1;
    return tcgetattr(0, &mode) || !(mode.c_lflag & ICANON);
}
""")
    cc("-Os", check, "-o", tests / "saved.elf")


def edit(vm, text):
    start = len(vm.serial())
    vm.line("run /tests/kilo.elf /tmp/example.txt")
    assert vm.wait_for_serial("HELP: Ctrl-S", start=start), vm.serial()[start:][-400:]
    vm.type(text)
    vm.key("ctrl", "s")
    assert vm.wait_for_serial("bytes written", start=start), vm.serial()[start:][-400:]
    vm.key("ctrl", "q")
    assert vm.wait_for_serial("ring 3 exit status 0\n", start=start), vm.serial()[start:][-400:]


if __name__ == "__main__":
    digest = "79e62c23fdf369fa0cbbeaab9fd8ae2848dcc0156faf6efc89ea274528b39723"
    with source_port("kilo-323d93b29bd89a2cb446de90c4ed4fea1764176e", digest, compile_editor) as vm:
        edit(vm, "world")
        edit(vm, "hello ")
        assert "hello world\n" in vm.run_program("cat", args="/tmp/example.txt")
        vm.line("desktop")
        assert vm.wait_for_serial("desktop starting"), vm.serial()[-500:]
        start = len(vm.serial())
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("[page] shell.elf", start=start), vm.serial()[start:]
        vm.line("run /tests/kilo.elf /tmp/example.txt")
        assert vm.wait_for_serial("[page] kilo.elf", start=start), vm.serial()[start:]
        # PTY output goes to Terminal, not the serial debug console.
        time.sleep(0.5)
        vm.type("pty ")
        vm.key("ctrl", "s")
        vm.key("ctrl", "q")
        assert vm.wait_for_serial("ring 3 exit status 0\n", start=start), vm.serial()[start:]
        vm.run_program("saved")
        print("8 MiB Pentium: stock Kilo edits, save, reopen and restore on console and PTY: OK")
