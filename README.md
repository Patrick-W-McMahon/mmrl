<p align="center">
  <img src="docs/assets/mmrl-banner.svg" alt="MMRL: Multimedia Relay Library for video, audio, and images" width="100%">
</p>

# Multimedia Relay Library

**Native media discovery and downloading for C and C++ applications, with Lua adapters for site-specific rules.**

[MIT License](LICENSE) · [Getting started](docs/getting-started.md) · [Architecture](docs/architecture.md) · [Contributing](CONTRIBUTING.md)

> **Project status: milestone 7 of the [roadmap](docs/roadmap.md).** MMRL loads Lua site adapters, fetches pages with its built-in transport (or the host's), finds media on sites with no adapter, searches, pages through playlists, picks formats with yt-dlp's `-f` and `-S` syntax, downloads over HTTP, HLS, DASH and Smooth Streaming, and merges and post-processes with an external ffmpeg, all through its C API. It writes and converts subtitles and thumbnails and embeds them. The `mmrl` command takes every yt-dlp option and runs downloads, listing, `--exec` and playlist files the way yt-dlp does; [docs/options.md](docs/options.md) shows each option's status. No release builds are available yet.

MMRL aims to do everything [yt-dlp](https://github.com/yt-dlp/yt-dlp) does, as a native library for C and C++ applications with a command-line tool on top. Site rules live in Lua adapters, so a site can be added or fixed without rebuilding the library. A host can use discovery on its own and handle downloads itself, or, once those milestones land, let MMRL download and post-process too.

## How it fits together

```mermaid
flowchart LR
    A["C or C++ host"] --> B["Public C API"]
    B --> C["Native discovery core"]
    C --> D{"Matching site adapter?"}
    D -->|Yes| E["Lua adapter<br/>Caller-supplied directory"]
    D -->|No match| F["Generic discovery<br/>Direct media and standard streams"]
    E --> G["Validated media candidates"]
    F --> G
    G --> H["Host decides how to handle them"]
```

The native core owns networking and validation. Lua supplies the site rules, in a sandbox with no file or system access. The host passes an explicit adapter directory and receives results or a clear unsupported response. See the [architecture guide](docs/architecture.md) for layer responsibilities and trust boundaries.

## Documentation

| Guide | What it covers |
| --- | --- |
| [Getting started](docs/getting-started.md) | Building, linking, and the C API with a working example |
| [Architecture](docs/architecture.md) | Discovery layers, routing, and trust boundaries |
| [Lua adapter guide](docs/lua-adapters.md) | Writing an adapter, the `mmrl.*` helpers, limits, and fixture tests |
| [Roadmap](docs/roadmap.md) | Every yt-dlp feature area, MMRL's status, and the milestones to parity |
| [Options](docs/options.md) | Every yt-dlp option and what `mmrl` does with it |

## Roadmap

1. Done: C header, static and shared libraries, C and C++ link tests.
2. Done: Lua adapter framework with a sandbox, limits, result checks and fixture tests.
3. Done: built-in HTTP transport (WinHTTP or libcurl) and generic discovery for direct media, HTML5 players, Open Graph and JSON-LD.
4. Done: the full info model, playlists, search, embeds and yt-dlp-compatible JSON output.
5. Done: format selection and sorting with yt-dlp's `-f` and `-S` syntax and defaults.
6. Done: downloading over HTTP, HLS, DASH and Smooth Streaming, with resume, retries, progress, AES-128 HLS keys and yt-dlp's output templates.
7. Done: merging and post-processing with an external ffmpeg: fixups, extract audio, remux, recode, metadata and chapters.
8. Done: subtitles, thumbnails, the description and info JSON, written, converted and embedded.
9. Done: split and removed chapters, SponsorBlock, metadata parsing, xattrs and comments.
10. In progress: the `mmrl` command. It reads every yt-dlp option and configuration file and runs downloads, listing, `--exec`, playlist files and `--concat-playlist` the way yt-dlp does; the remaining downloader options come next.
11. Planned: authentication and cookies, then site coverage.

The [roadmap](docs/roadmap.md) maps each yt-dlp feature area to these milestones.

## Project resources

[Contribute](CONTRIBUTING.md) · [Code of Conduct](CODE_OF_CONDUCT.md) · [Support](SUPPORT.md) · [Security](SECURITY.md) · [Accessibility](ACCESSIBILITY.md)

MMRL is licensed under the [MIT License](LICENSE). It includes [Lua](https://www.lua.org/) 5.4, also under the MIT License; see [third-party code](third_party/README.md).
