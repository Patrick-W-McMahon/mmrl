# Getting started

**Design preview:** There is no published header, binary, or build command yet. This document describes how integration is intended to work.

## Pick a library form

| Use case | Planned Windows artifact |
| --- | --- |
| Link MMRL into your executable | A static `.lib` |
| Load MMRL as a separate runtime dependency | A DLL plus a distinctly named import `.lib` |

Both forms will share one C-compatible header. A C++ application can use the same public functions without depending on the library's internal C++ types.

## Integrate from your application

1. Ship or install a trusted Lua adapter directory controlled by your application.
2. Pass its path explicitly when creating an MMRL instance. MMRL will not infer it from the DLL location or current working directory.
3. Give the instance a URL you have permission to process.
4. Read the discovered media candidates, or handle an unsupported or error result.
5. Decide in your app whether to download or convert a candidate. MMRL discovery does not imply that a download is authorized.

The initial C and C++ examples will be added here once they build and run against the published header. For the design meanwhile, see [Architecture](architecture.md) and [Lua adapters](lua-adapters.md).
