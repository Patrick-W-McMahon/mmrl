# Lua adapter guide

**Design preview:** the adapter manifest, Lua functions, and result schema are not finalized.

The host passes an explicit directory to MMRL. An app might distribute a directory like this:

```text
my-app/
  adapters/
    example-site.lua
    another-site.lua
```

The directory can be located anywhere the app can read; it is not required to sit beside the shared library.

A rule should declare the hostnames it handles, read only responses supplied by the native host, and return structured video, audio, or image candidates. The native core validates returned URLs and applies the same network limits to adapters and generic discovery. Only load scripts your application trusts.

For every new rule, include a small synthetic or redistributable fixture, an expected positive result, and a no-match case. Do not include credentials, private URLs, or copied pages without permission. See [Contributing](../CONTRIBUTING.md).
