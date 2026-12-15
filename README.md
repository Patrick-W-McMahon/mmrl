<p align="center">
  <img src="docs/assets/mmrl-banner.svg" alt="MMRL: Multimedia Relay Library for video, audio, and images" width="100%">
</p>

# Multimedia Relay Library

**Native media discovery for C and C++ applications, with Lua adapters for site-specific rules.**

[MIT License](LICENSE) · [Getting started](docs/getting-started.md) · [Architecture](docs/architecture.md) · [Contributing](CONTRIBUTING.md)

> **Project status: C ABI bootstrap.** The public header and source builds expose only the ABI version. Media discovery and Lua adapters are still planned. No downloadable builds or install targets are available.

MMRL is intended to help a host application find video, audio, and image sources on pages its primary downloader cannot handle. It returns media candidates to the host rather than taking over the application's download or conversion workflow. MMRL is a standalone library and is not tied to Media Studio.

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

The native core owns networking and validation. Lua supplies the site rules. The host passes an explicit adapter directory and receives results or a clear unsupported response. See the [architecture guide](docs/architecture.md) for layer responsibilities and trust boundaries.

## Documentation

| Guide | What it covers |
| --- | --- |
| [Getting started](docs/getting-started.md) | Planned integration lifecycle, C/C++ interface, and Windows library choices |
| [Architecture](docs/architecture.md) | Discovery layers, routing, and trust boundaries |
| [Lua adapter guide](docs/lua-adapters.md) | Directory layout, rule lifecycle, and fixture expectations |

## First milestone

1. Bootstrap complete: one C-compatible header and static and shared targets.
2. Bootstrap complete: C and C++ smoke tests link both forms.
3. Load one trusted Lua adapter from a caller-supplied directory and test it with a local fixture.
4. Add generic discovery for direct media sources and report when no supported source is found.

## Project resources

[Contribute](CONTRIBUTING.md) · [Code of Conduct](CODE_OF_CONDUCT.md) · [Support](SUPPORT.md) · [Security](SECURITY.md) · [Accessibility](ACCESSIBILITY.md)

MMRL is licensed under the [MIT License](LICENSE).
