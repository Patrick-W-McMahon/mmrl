# Getting started

The bootstrap exposes one function, `mmrl_abi_version()`, via `mmrl/mmrl.h`. It returns `1`. Discovery and Lua adapters are not implemented yet.

## Build and test the bootstrap

From the repository root with CMake and Visual Studio C/C++ tools installed:

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Use a separate build directory and `-A Win32` for x86. Both builds exercise C and C++ consumers of the static and shared libraries.

## Pick a library form

| Use case | Windows build artifact |
| --- | --- |
| Link MMRL into your executable | A static `.lib` |
| Load MMRL as a separate runtime dependency | A DLL plus a distinctly named import `.lib` |

Both forms share one C-compatible header. A C++ application can use the same public functions without depending on the library's internal C++ types.

## Planned discovery integration

1. Ship or install a trusted Lua adapter directory controlled by your application.
2. Pass its path explicitly when creating an MMRL instance. MMRL will not infer it from the DLL location or current working directory.
3. Give the instance a URL you have permission to process.
4. Read the discovered media candidates, or handle an unsupported or error result.
5. Decide in your app whether to download or convert a candidate. MMRL discovery does not imply that a download is authorized.

See the link smoke tests under `tests/` for the current API. For the discovery design, see [Architecture](architecture.md) and [Lua adapters](lua-adapters.md).
