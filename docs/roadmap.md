# Roadmap: replacing yt-dlp

MMRL's goal is to do everything [yt-dlp](https://github.com/yt-dlp/yt-dlp) does, as a native C/C++ library with a command-line tool on top. Site support lives in Lua adapters instead of Python extractors, so sites can be added or fixed without rebuilding the library.

This page lists what yt-dlp offers, where MMRL stands on each area, and the milestones that get there. MMRL's code is its own: yt-dlp is a reference for behavior and option names, not code to translate line by line.

## What changes from the original plan

The first README roadmap stopped at discovery: MMRL would find media and the host would download it. Replacing yt-dlp means MMRL also downloads, merges, post-processes and ships a CLI. Discovery stays usable on its own, so a host can still stop after `mmrl_discover` and handle downloads itself.

| Original README milestone | Where it lives now |
| --- | --- |
| 1. One C header, static and shared targets | Milestone 0, done |
| 2. C and C++ smoke tests for both forms | Milestone 0, done |
| 3. Load a trusted Lua adapter from a caller-supplied directory, test it with a local fixture | Milestone 1, done |
| 4. Generic discovery for direct media, report when nothing is supported | Milestone 2, done |

## Feature map

Status: **Done**, **Next** (the coming milestone), **Planned**, or **Not planned**.

| yt-dlp area | What it covers | MMRL | Milestone |
| --- | --- | --- | --- |
| Extractor framework | Per-site extractors, URL matching, plugins | Done: Lua adapters, host-name matching, sandbox, limits | 1 |
| Generic extractor | Direct media links, HTML5 `<video>`/`<audio>`, Open Graph, JSON-LD, embeds | Done: embedded players on sites an adapter handles are followed into that adapter | 2, 3 |
| Networking | HTTP client, redirects, timeouts, retries, headers, proxies, IPv4/IPv6 choice, rate limits | Done: built-in transport, redirects, timeouts, headers, POST, proxies. Retries, rate limits and IP version choice come with downloading | 2, 5 |
| Info model | Title, uploader, dates, duration, description, tags, view counts, thumbnails, chapters | Done: yt-dlp's info fields, checked strictly, with derived fields such as `upload_date` and `duration_string` | 3 |
| Playlists and channels | Lazy, paged entries, `--playlist-items`, reverse and random order | Done: playlist results, url entries, pages on demand. `--playlist-items`, reverse and random order come with the CLI | 3, 7 |
| Search | `ytsearch:`-style prefixes | Done: `prefix:`, `prefixN:` and `prefixall:` routed to the adapter that offers the prefix | 3 |
| JSON output | `-j`, `-J`, `--print`, `--simulate` | Done in the API: `mmrl_result_json` and, after selection, `mmrl_selection_json`, in the shape of `yt-dlp -J` with `requested_formats` and `requested_downloads`. The options come with the CLI | 3, 4, 7 |
| Formats | Multiple formats per item, `-F` listing | Done in the API: codecs, frame rate, bitrates, sample rate, channels, sizes, protocol. `-F` comes with the CLI | 3, 7 |
| Format selection | `-f` selector language (`bv*+ba/b`, filters, merging), `-S` sorting | Done in the API, same syntax and defaults: `mmrl_select_formats`. The options come with the CLI | 4, 7 |
| HTTP downloads | Resume, ranges, chunked download, retries, `.part` files, rate limit | Planned | 5 |
| Streaming protocols | HLS, DASH, ISM, live streams, live from start, fragment concurrency | Planned | 5 |
| HLS AES-128 | Segments whose key the playlist itself serves | Planned | 5 |
| Output templates | `-o` with fields, paths, filename sanitizing, `--restrict-filenames` | Planned | 5 |
| Merging | Video and audio into one file with ffmpeg | Planned | 6 |
| Post-processing | Remux, recode, extract audio, embed metadata, subtitles, thumbnails and chapters, split chapters, SponsorBlock, `--exec` | Planned | 6 |
| Subtitles | List, download, automatic captions, convert formats | Planned | 6 |
| Comments and live chat | Download as JSON | Planned | 6 |
| CLI | An `mmrl` command with yt-dlp-compatible options where they make sense | Planned | 7 |
| Config files | Global, user and portable config, `--config-locations`, aliases | Planned | 7 |
| Filters and archive | `--match-filter`, date ranges, `--download-archive`, `--max-downloads`, `--break-on-existing` | Planned | 7 |
| Progress | Progress output and templates, quiet and verbose modes | Planned | 7 |
| Authentication | `--username`/`--password`, `.netrc`, two-factor prompts, video passwords | Planned | 8 |
| Cookies | Cookies kept across a discovery's requests, Netscape cookie files, cookies from a browser profile | Planned | 8 |
| Site coverage | yt-dlp ships over a thousand extractors | Planned, adapter by adapter | 9 |
| Updates | `-U` self-update, update channels | Planned: library releases plus signed adapter bundles | 9 |
| Embedding API | yt-dlp's Python `YoutubeDL` class | Started: C API | 1 onward |
| DRM-protected media | Widevine, PlayReady, FairPlay | Not planned: yt-dlp does not do this either, and MMRL will not | |
| Getting around blocks | Forged geo headers (`--geo-bypass`), browser TLS impersonation | Not planned for now: these get around a site's access controls, which MMRL's architecture rules out. Needs a decision before anything is built. | |

## Milestones

### 0. Bootstrap (done)

One C header, static and shared libraries, C and C++ link tests.

### 1. Lua adapter framework (done)

- Public C API: instances, configuration, `mmrl_discover`, results with typed media candidates, status codes and error messages.
- Adapters are `*.lua` files in a directory the host names. Each declares a name, the hosts it handles (exact names or `*.example.com`) and an `extract` function.
- Each adapter runs in its own Lua 5.4 state with no file, OS, module or debug access, with memory and instruction limits that `pcall` cannot get around.
- Host functions: `mmrl.fetch`, `mmrl.resolve_url`, `mmrl.json_decode`, `mmrl.html_unescape`.
- Adapters never open connections. MMRL checks each URL and passes it to the host's fetch callback, with per-response size and per-discovery fetch-count limits.
- MMRL checks every result: URL schemes, unique format IDs, field types and ranges.
- Tests run against local fixtures only.

### 2. Transport and generic discovery (done)

- Built-in transport, used when the host gives no fetch callback: WinHTTP on Windows, libcurl on Linux and macOS (`MMRL_TRANSPORT` picks or turns it off). Only http and https, on the first request and every redirect.
- Config for the user agent, proxy, per-request timeout and redirect limit.
- Request options for adapters: method (`GET`, `POST`, `HEAD`), headers (including `Range`), POST bodies, a smaller size limit, truncating instead of failing, and failing on non-2xx statuses. Responses carry headers and the content type.
- Fetch callbacks can read the request (method, headers, body) and report response headers and an error message.
- Every media candidate has a protocol: `http`, `hls` or `dash`, set by the adapter or worked out from the extension and media type.
- Generic discovery when no adapter lists the host: direct links to media files, playlists and pictures by content type or extension; HTML5 `<video>`, `<audio>` and `<source>` tags; Open Graph and Twitter card tags; JSON-LD `VideoObject` and `AudioObject`; `<base href>`. It is a Lua file compiled into the library and runs in the same sandbox as other adapters.
- When generic discovery finds nothing, the result is "unsupported", with a message that says so.
- Tests: fixture pages for each generic case, request options through a test callback, and a loopback HTTP server that checks the real transport (redirects, a redirect to `file:`, redirect loops, POST, size limits, timeouts) on every CI platform.

Moved to later milestones: retries and rate limits (5), cookies kept across a discovery (8), following embeds into other adapters (3).

### 3. Info model, playlists and JSON output (done)

- Results have a type, as in yt-dlp: video, playlist or url. MMRL follows url results at the top level, up to three pages deep, and refuses loops.
- yt-dlp's info fields: ids, title, description, uploader and channel, dates and timestamps, duration, counts, rating, age limit, live status, availability, tags, categories, cast, thumbnails, chapters, subtitles and automatic captions, series and music fields. Per-format codecs, frame rate, bitrates, sample rate, channels, sizes, note and language.
- Results are checked strictly: unknown fields and bad values are rejected with a message naming the field.
- MMRL fills in what yt-dlp derives: dates from timestamps, `duration_string`, `is_live` and `was_live`, the best thumbnail, `webpage_url`, `original_url`, `extractor`, a fallback `id`.
- Playlists with url and video entries, paged on demand through an adapter's `page` function and `mmrl_discover_more`.
- Search with `prefix:`, `prefixN:` and `prefixall:` targets, routed to the adapter that declares the prefix.
- Generic discovery follows `<iframe>`, `<embed>`, `og:video` and `twitter:player` players on sites an adapter handles.
- `mmrl_result_json` writes yt-dlp `-J` JSON, with yt-dlp's format fields, protocol names, `resolution`, `ext` fallbacks and `_type` entries.
- C API: result kinds, metadata by field name, entries, paging, `mmrl_version`. ABI version 4.

Moved to later milestones: `--playlist-items`, reverse and random order, and `-F` (7); the format fields that selection fills in, such as `format_id` merges and `requested_formats` (4).

### 4. Format selection and sorting (done)

- yt-dlp's `-f` selector language: `best`, `worst`, `bv`, `ba`, `bv*`, `ba*`, `b.N`, extensions, format ids, `all`, `mergeall`, `/` fallbacks, `+` merges, `,` lists, `( )` groups, and numeric and text filters such as `[height<=720]`, `[filesize<50M]`, `[fps>?30]`, `[format_id^=dash]` and `[vcodec~='^av01']`.
- yt-dlp's `-S` sort keys with limits (`res:720`), nearest values (`res~800`), reversal (`+size`), aliases, `--prefer-free-formats` and `--format-sort-force`, and yt-dlp's default order.
- yt-dlp's defaults: `bestvideo*+bestaudio/best`, or `best/bestvideo+bestaudio` for live streams and when merging is off. Merged downloads get yt-dlp's container choice, or `--merge-output-format`, and its rules for multiple video and audio streams.
- New media fields for adapters: `preference`, `quality`, `language_preference`, `source_preference`, `dynamic_range` and `has_drm`. Formats marked `has_drm` are listed but never selected.
- `mmrl_result_json` lists formats worst first, as yt-dlp does, and fills in `filesize_approx` from bitrate and duration.
- C API: `mmrl_select_formats`, the selection's downloads and streams, the sorted list, and `mmrl_selection_json`. New status `MMRL_ERR_NO_FORMAT`. ABI version 5.
- Tests built from the cases in yt-dlp's own test suite, plus an end-to-end test through an adapter.

Known differences: a selector nested more than 64 levels deep, or longer than 4096 characters, is rejected. A decimal filter value such as `[fps>29.97]` is compared as written, where yt-dlp drops the fraction.

### 5. Downloading

- HTTP downloads with resume, retries, `.part` files and rate limits.
- HLS and DASH (and ISM) with concurrent fragments, live streams and AES-128 HLS keys served by the playlist.
- Output templates and filename sanitizing, with Windows path rules.
- Progress callbacks in the C API.

### 6. Post-processing

- Run an external ffmpeg found on the system or named by the host; MMRL will not link ffmpeg.
- Merge, remux, recode, extract audio, embed metadata, subtitles, thumbnails and chapters, split by chapters, SponsorBlock segments, `--exec` hooks.
- Subtitle download and conversion, comments and live chat to JSON.

### 7. The `mmrl` command

- A CLI built only on the public C API, with yt-dlp-compatible option names where they make sense.
- Config files, aliases, filters, download archive, `--print` and progress templates.
- A compatibility table listing every yt-dlp option and MMRL's status for it.

### 8. Authentication and cookies

- Credentials, `.netrc`, two-factor prompts through a host callback.
- Netscape cookie files, and cookies read from the user's own browser profile on request.

### 9. Site coverage and updates

- Write adapters, most-used sites first, each with synthetic fixtures. Some large sites, YouTube among them, need site JavaScript to run before they give playable URLs. Running that safely needs a decision (an embedded JavaScript engine with the same sandbox and limits as Lua) before those adapters are built.
- Release builds of the library and CLI, and a signed adapter bundle that can update without a new library release.
- A live-site check job, kept separate from the fixture tests.

## Ground rules

- No DRM circumvention, now or later.
- Fixture tests use synthetic pages or content that may be redistributed. No captured site pages, cookies or credentials in the repository.
- The C API stays usable from C and C++. Anything the CLI can do, a host can do through the library.
