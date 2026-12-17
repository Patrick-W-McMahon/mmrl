# Third-party code

| Directory | Project | Version | License |
| --- | --- | --- | --- |
| `lua/` | [Lua](https://www.lua.org/) | 5.4.9 (tag `v5.4.9`, commit `312b9ef`) | MIT, see [`lua/LICENSE`](lua/LICENSE) |

## Lua

Only the Lua core and the libraries MMRL exposes to adapters are vendored: base, coroutine, math, string, table and utf8. The `io`, `os`, `package` and `debug` libraries, the standalone interpreter and the test harness are left out on purpose, so adapters cannot reach files, processes or native modules.

The files are unmodified. `src/lua_build.cpp` compiles them as one C++ translation unit, so a Lua error unwinds C++ frames with an exception instead of `longjmp`.

To update, copy the same files from a new Lua release, then update this table and `lua/LICENSE`.
