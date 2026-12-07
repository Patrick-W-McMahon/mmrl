# MMRL: Multimedia Relay Library

MMRL is an early-stage native library for discovering video, audio, and image sources on websites that a primary downloader does not support. It is a standalone open-source project; it does not require Media Studio.

## Planned interface

- One C-compatible public header for C and C++ projects.
- Static and shared CMake build targets. On Windows the shared build will ship a DLL and import library, named distinctly from the static library.
- The calling app supplies an explicit Lua adapter directory when configuring a library instance. No implicit search relative to the DLL or working directory.
- Trusted Lua adapters describe website-specific matching and extraction. The native host owns networking, limits, and file access. Adapters return structured media candidates instead of downloading files.
- If no adapter matches, try generic direct-media and standard-stream discovery. Access controls, DRM, and browser session cookies are out of scope for the first milestone.

## Status

Planning and initial setup. Lua adapters, discovery, and binary releases are not available yet.

## License

MIT. See [LICENSE](LICENSE).
