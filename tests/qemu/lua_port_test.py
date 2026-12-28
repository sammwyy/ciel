#!/usr/bin/env python3
"""Compile the stock Lua compiler and interpreter, then run source and bytecode."""
from source_port import source_port


def compile_lua(root, tests, cc):
    src = root / "src"
    runtime = sorted(p for p in src.glob("*.c") if p.stem not in ("lua", "luac"))
    for program in ("lua", "luac"):
        cc("-Os", "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
           *runtime, src / f"{program}.c", "-lm", "-o", tests / f"{program}.elf")
    (tests / "script.lua").write_text(r"""
assert(_VERSION == "Lua 5.4")
local ok, err = pcall(function() error("caught") end)
assert(not ok and string.match(err, "caught"))
local co = coroutine.create(function(x) coroutine.yield(x * 3); return 7 end)
assert(select(2, coroutine.resume(co, 14)) == 42)
assert(select(2, coroutine.resume(co)) == 7)
local values = {}
for i = 1, 500 do values[i] = "key" .. (501-i) end
table.sort(values)
assert(values[1] == "key1" and values[#values] == "key99")
assert(math.sqrt(6.25) == 2.5 and tonumber("1.25e-2") == 0.0125)
assert(os.date("!%Y-%m-%d", 951865200) == "2000-02-29")
local f = assert(io.tmpfile())
assert(f:write("Lua\0Ciel"))
assert(f:seek("set", 0) == 0 and f:read("a") == "Lua\0Ciel")
assert(f:close())
collectgarbage("collect")
""")


if __name__ == "__main__":
    digest = "4f18ddae154e793e46eeab727c59ef1c0c0c2b744e7b94219710d76f530629ae"
    with source_port("lua-5.4.8", digest, compile_lua) as vm:
        vm.run_program("lua", args="/tests/script.lua")
        vm.run_program("luac", args="-o /tmp/script.luac /tests/script.lua")
        vm.run_program("lua", args="/tmp/script.luac")
        print("Unmodified Lua 5.4.8 and luac on Pentium, 8 MiB: OK")
