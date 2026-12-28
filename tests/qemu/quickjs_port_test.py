"""Exercise the QuickJS engine in a private i586 image, without its Unix shell."""
from source_port import source_port


def compile_engine(root, tests, cc):
    # Ciel's localtime is UTC. Avoid depending on a BSD struct tm extension.
    src = root / "quickjs.c"
    original = src.read_text()
    assert original.count("res = -tm.tm_gmtoff / 60;") == 1
    src.write_text(original.replace("res = -tm.tm_gmtoff / 60;", "res = 0;"))
    probe = root / "probe.c"
    probe.write_text(r"""
#include <stdio.h>
#include "quickjs.h"

int main(void)
{
    JSRuntime *rt = JS_NewRuntime();
    if (!rt)
        return 1;
    JS_SetMaxStackSize(rt, 48 * 1024);
    JS_SetMemoryLimit(rt, 1024 * 1024);
    JSContext *ctx = JS_NewContext(rt), *job;
    if (!ctx)
        return 2;
    const char script[] =
        "class Box { #x; constructor(x){this.#x=x} value(){return this.#x} }"
        "let a = new Uint32Array(512), done = false;"
        "for (let i=0; i<a.length; ++i) a[i]=i+1;"
        "let map = new Map(Array.from(a, n=>[n,new Box(n)]));"
        "async function run(){let sum=0n; for(let v of map.values()) sum+=BigInt(v.value());"
        "return (await Promise.resolve(sum)) === 131328n && /\\p{Letter}/u.test('\\u03a3')"
        " && Math.acosh(1)===0 && new Date(0).getTimezoneOffset()===0;}"
        "run().then(v=>done=v);";
    JSValue value = JS_Eval(ctx, script, sizeof(script)-1, "test.js", JS_EVAL_TYPE_GLOBAL);
    int failed = JS_IsException(value);
    JS_FreeValue(ctx, value);
    int n = 0;
    while (!failed && (n = JS_ExecutePendingJob(rt, &job)) > 0) {}
    if (!failed && n == 0) {
        value = JS_Eval(ctx, "done", 4, "check.js", JS_EVAL_TYPE_GLOBAL);
        failed = !JS_IsBool(value) || JS_ToBool(ctx, value) != 1;
        JS_FreeValue(ctx, value);
    } else {
        failed = 1;
    }
    JS_FreeContext(ctx);
    JS_RunGC(rt);
    JS_FreeRuntime(rt);
    return failed ? 3 : 0;
}
""")
    sources = [root / f"{name}.c" for name in ("quickjs", "libregexp", "libunicode", "cutils", "dtoa")]
    cc("-Os", "-include", "malloc.h", '-DCONFIG_VERSION="2025-09-13"',
       *sources, probe, "-lm", "-o", tests / "quickjs.elf")


if __name__ == "__main__":
    digest = "996c6b5018fc955ad4d06426d0e9cb713685a00c825aa5c0418bd53f7df8b0b4"
    with source_port("quickjs-2025-09-13", digest, compile_engine) as vm:
        vm.run_program("quickjs")
        print("8 MiB Pentium: QuickJS classes, BigInt, typed arrays, Unicode and async jobs: OK")
