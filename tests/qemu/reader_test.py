"""Open through the catalog and check the selected page from another process."""
import sys
import time

from qemu_test import Ciel, finish_portal, portal


def exercise(vm):
    assert vm.wait_for_serial("desktop starting")
    vm.key("ctrl", "alt", "t")
    assert vm.wait_for_serial("[page] shell.elf")
    for path, marker in (("/apps/document_viewer.app/assets/coast.pdf", "lighthouse"),
                         ("/tests/lib/notes.docx", "crossing"),
                         ("/tests/lib/notes.odt", "sunset")):
        vm.start_jobs("open " + path, "'Document Viewer'")
        time.sleep(.35)
        vm.key("f5")
        vm.key("equal")
        vm.key("end")
        time.sleep(.35)
        if path.endswith(".pdf"):
            portal(vm, "Open file")
            finish_portal(vm, cancel=True)
            time.sleep(.3)
        vm.key("ctrl", "f")
        vm.line(marker)
        vm.key("esc")
        vm.key("ctrl", "c")
        time.sleep(.25)
        start = len(vm.serial())
        vm.key("esc")
        assert vm.wait_for_serial("exit main.elf:", 5, start), vm.serial()[start:]
        vm.run_program("documents", args="copied " + marker)
    print("8 MiB: PDF, DOCX, ODT, reload, navigation and page text transfer: OK")


if __name__ == "__main__":
    vm = Ciel(sys.argv[1], mem=8, verbose=False)
    try:
        vm.start()
        exercise(vm)
    finally:
        vm.stop()
        vm.cleanup()
