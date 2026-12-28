"""Run JavaScript with the stock Duktape amalgamation in a temporary image."""
from source_port import source_port


def compile_engine(root, tests, cc):
    src = root / "src"
    probe = root / "probe.c"
    probe.write_text(r"""
#include <stdio.h>
#include "duktape.h"

int main(void)
{
    FILE *f = fopen("/tests/test.js", "rb");
    char script[2048];
    if (!f)
        return 1;
    size_t n = fread(script, 1, sizeof(script), f);
    if (!n || n == sizeof(script) || ferror(f) || fclose(f))
        return 2;
    duk_context *ctx = duk_create_heap_default();
    if (!ctx)
        return 3;
    int error = duk_peval_lstring(ctx, script, n);
    if (error)
        puts(duk_safe_to_string(ctx, -1));
    int ok = !error && duk_is_number(ctx, -1) && duk_get_number(ctx, -1) == 125250;
    duk_pop(ctx);
    duk_gc(ctx, 0);
    duk_destroy_heap(ctx);
    return ok ? 0 : 4;
}
""")
    # Select upstream's portable C time provider, not Unix strptime.
    cc("-Os", "-U__unix", "-U__unix__", "-Uunix", "-I", src,
       src / "duktape.c", probe, "-lm", "-o", tests / "js.elf")
    (tests / "test.js").write_text(r"""
(function () {
    'use strict';
    function add(n) { return function (x) { return n + x; }; }
    var numbers = [], plus = add(1);
    for (var i = 0; i < 500; i++) numbers.push(plus(i));
    var rows = JSON.parse(JSON.stringify({numbers:numbers})).numbers;
    if (!/^ciel-\d+$/.test("ciel-586") || Math.sqrt(6.25) !== 2.5)
        throw new Error("regex or math");
    if (new Date(Date.UTC(2000, 1, 29)).getUTCDate() !== 29)
        throw new Error("calendar");
    try { JSON.parse("{"); } catch (e) {
        if (e instanceof SyntaxError)
            return rows.reduce(function (sum, n) { return sum + n; }, 0);
    }
    return -1;
}());
""")


if __name__ == "__main__":
    digest = "90f8d2fa8b5567c6899830ddef2c03f3c27960b11aca222fa17aa7ac613c2890"
    with source_port("duktape-2.7.0", digest, compile_engine) as vm:
        vm.run_program("js")
        print("8 MiB Pentium: Duktape 2.7.0 closures, JSON, dates, regex and exceptions: OK")
