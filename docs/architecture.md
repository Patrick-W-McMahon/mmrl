# Architecture

The diagram shows the whole planned library. The public C API, the adapter layer, result checks, yt-dlp-style results and JSON, the built-in transport and generic discovery exist today; downloading and post-processing are planned. See the [roadmap](roadmap.md).

```mermaid
flowchart TB
    A["Host application<br/>Chooses adapters and handles results"]
    B["Public C API<br/>Configuration, discovery and status"]
    C["Native C++ core<br/>Routing, transport, limits and result validation"]
    D["Site adapters<br/>Trusted Lua rules"]
    E["Generic discovery<br/>Direct media and standard streams"]
    F["Downloader<br/>HTTP, HLS and DASH"]
    G["Post-processing<br/>External ffmpeg"]
    A --> B --> C
    C --> D
    C --> E
    C --> F --> G
```

- **Host application:** chooses static or shared linking, supplies a trusted adapter path, and decides whether to stop after discovery or let MMRL download and convert.
- **Public C API:** defines the common configuration, result and lifetime rules for C and C++ callers.
- **Native core:** matches the parsed hostname, mediates network access, enforces limits, and checks results before returning them. Requests go to the host's fetch callback when it gives one, and otherwise to the built-in transport: WinHTTP on Windows, libcurl on Linux and macOS. Either way, only http and https URLs are fetched, including after redirects.
- **Lua adapters:** interpret responses for known sites. Each runs in its own Lua state with memory and instruction limits and no access to the file system, shell, native modules or browser session. Every request goes through the native core.
- **Generic discovery:** a Lua adapter compiled into the library, run in the same sandbox when no site adapter lists the host. It handles direct media links and pages that name their media in standard HTML, Open Graph or JSON-LD, and hands embedded players on sites an adapter handles to that adapter. It does not bypass access controls or DRM.
- **Downloader and post-processing:** fetch the chosen formats, then merge, remux or convert them with an ffmpeg the host provides or the system has.

Tests use local fixtures only. Live site checks will run separately, as described in the roadmap.
