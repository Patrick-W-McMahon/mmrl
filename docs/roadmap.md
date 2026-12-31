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
| Networking | HTTP client, redirects, timeouts, retries, headers, proxies, IPv4/IPv6 choice, rate limits | Done: built-in transport, redirects, timeouts, stall timeouts, headers, POST, proxies, download retries and rate limits. IP version choice comes with the CLI | 2, 5, 7 |
| Info model | Title, uploader, dates, duration, description, tags, view counts, thumbnails, chapters | Done: yt-dlp's info fields, checked strictly, with derived fields such as `upload_date` and `duration_string` | 3 |
| Playlists and channels | Lazy, paged entries, `--playlist-items`, reverse and random order | Done: playlist results, url entries, pages on demand, and in the CLI `--playlist-items`, reverse and random order, `--flat-playlist` and `--lazy-playlist` | 3, 7 |
| Search | `ytsearch:`-style prefixes | Done: `prefix:`, `prefixN:` and `prefixall:` routed to the adapter that offers the prefix | 3 |
| JSON output | `-j`, `-J`, `--print`, `--simulate` | Done: `mmrl_result_json` and `mmrl_selection_json` in the API, in the shape of `yt-dlp -J`, and `-j`, `-J`, `--print`, `--print-to-file`, the `--get-*` options and `-s` in the CLI | 3, 4, 7 |
| Formats | Multiple formats per item, `-F` listing | Done: codecs, frame rate, bitrates, sample rate, channels, sizes, protocol, and `-F` in the CLI | 3, 7 |
| Format selection | `-f` selector language (`bv*+ba/b`, filters, merging), `-S` sorting | Done, same syntax and defaults: `mmrl_select_formats` in the API, `-f` and `-S` in the CLI | 4, 7 |
| HTTP downloads | Resume, ranges, chunked download, retries, `.part` files, rate limit | Done in the API: `mmrl_download_selection` | 5 |
| Streaming protocols | HLS, DASH, ISM, live streams, live from start, fragment concurrency | Done in the API: HLS, DASH and ISM manifests and fragment downloads with resume, live HLS. Live from start and concurrent fragments are planned | 5, 7 |
| HLS AES-128 | Segments whose key the playlist itself serves | Done | 5 |
| Output templates | `-o` with fields, paths, filename sanitizing, `--restrict-filenames` | Done in the API: yt-dlp's template syntax and filename rules, checked against yt-dlp | 5 |
| Merging | Video and audio into one file with ffmpeg | Done in the API: `mmrl_postprocess` runs an external ffmpeg | 6 |
| Post-processing | Remux, recode, extract audio, embed metadata, subtitles, thumbnails and chapters, split chapters, SponsorBlock, `--exec` | Done in the API: fixups, extract audio, remux, recode, metadata and chapters, embedded subtitles, thumbnails and info JSON, converted subtitles and thumbnails, `-P temp:` and the final move, `--postprocessor-args`, `--split-chapters`, `--remove-chapters`, SponsorBlock, `--parse-metadata`, `--replace-in-metadata` and `--xattrs`, and in the CLI `--exec` and `--concat-playlist` | 6, 6b, 6c, 7 |
| Subtitles | List, download, automatic captions, convert formats | Done in the API: `--write-subs`, `--write-auto-subs`, `--sub-langs`, `--sub-format`, `--convert-subs` (TTML included), `--embed-subs`, and `--list-subs` in the CLI | 6b, 7 |
| Files beside the video | Thumbnails, description, info JSON, internet shortcuts | Done in the API: `--write-thumbnail`, `--write-all-thumbnails`, `--convert-thumbnails`, `--embed-thumbnail`, `--write-description`, `--write-info-json`, `--write-link` and its kinds, `--skip-download` | 6b |
| Comments and live chat | Download as JSON | Comments done, from an adapter's `comments` function. Live chat comes with the site adapters that need it | 6c, 9 |
| CLI | An `mmrl` command with yt-dlp-compatible options where they make sense | In progress: every option, with yt-dlp's checks and settings, yt-dlp's download loop, listing, `--exec` and playlist files. The [options table](options.md) shows each option's status; the options still to act on come with milestones 8 and 9 | 7, 7e |
| Config files | Global, user and portable config, `--config-locations`, aliases | Done: yt-dlp's search order under `mmrl.conf` names | 7 |
| Filters and archive | `--match-filter`, date ranges, `--download-archive`, `--max-downloads`, `--break-on-existing` | Done, with yt-dlp's filter language and messages | 7 |
| Progress | Progress output and templates, quiet and verbose modes | Done: yt-dlp's progress lines, `--newline`, `--progress-template`, `-q`, `--verbose`. Colors are planned | 7 |
| Authentication | `--username`/`--password`, `.netrc`, two-factor prompts, video passwords | Done for adapters that sign in. TV provider sign-in (`--ap-mso`) is planned | 8 |
| Cookies | Cookies kept across a discovery's requests, Netscape cookie files, cookies from a browser profile | In progress | 8 |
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

### 5. Downloading (done)

- Output templates: yt-dlp's `-o` syntax with conversions, date formats, math, alternatives, defaults, replacements and nested fields, plus its filename sanitizing, `--restrict-filenames` and `--windows-filenames`. Checked against yt-dlp with generated cases.
- HLS, DASH and Smooth Streaming manifests read as yt-dlp reads them, and `mmrl.m3u8_formats`, `mmrl.mpd_formats` and `mmrl.ism_formats` for adapters. Checked against yt-dlp with about 8,000 generated cases.
- HTTP downloads with `.part` files, resume, chunks, retries, rate limits and size limits, checking each answer's `Content-Range`.
- Fragment downloads for HLS, DASH and ISM, resumable through a `.ytdl` file, with fragment retries and skipping. HLS segment lists, Smooth Streaming headers and AES-128 keys are checked against yt-dlp; AES is also checked against the FIPS-197 and SP 800-38A test vectors. Live HLS streams are followed until they end.
- C API: `mmrl_download_selection` with a progress callback that can stop a download, `mmrl_prepare_filename`, new status `MMRL_ERR_CANCELLED`. ABI version 6, library version 0.5.0.
- The transport streams bodies to disk and has a stall timeout, so a large file is not held in memory or cut off by the request timeout.
- Tests against a fake server: resume, cancel, retries, dropped connections, servers that ignore ranges, chunks, merges, HLS with keys, DASH gaps and ISM headers.

Known differences from yt-dlp:

- Fragments download one at a time; `--concurrent-fragments` and `--live-from-start` come with the CLI. Each fragment is held in memory (up to 1 GiB) before it is written.
- The `.ytdl` resume file has MMRL's own fields, so yt-dlp and MMRL cannot resume each other's fragment downloads.
- When an HLS download resumes, yt-dlp numbers the remaining segments from the first, so a segment's default IV can come out wrong; MMRL keeps each segment's own media sequence and byte range.
- A fragment URL that starts with `//` takes the playlist's scheme; yt-dlp fetches it over plain http.
- DASH segment templates take integer and string formats such as `$Number%05d$`; float formats are rejected. Fragmented subtitles and storyboards are left out.
- Output templates: no Unicode normalization for the `U` conversion, no `~` expansion, no writing to standard output (`-o -`). Windows device names such as `CON` are made safe on every system; `%x`, `%o` and `%q` work. Case conversions only change ASCII letters.
- Smooth Streaming language codes must be ASCII. Where a manifest has a duration that yt-dlp fails on, MMRL leaves the duration out.

### 6. Merging and post-processing (done)

- `mmrl_postprocess` runs on a finished download: merging, the fixups yt-dlp applies (stretched pixel ratio, DASH m4a, MPEG-TS in MP4 from HLS, duplicate MOOV atoms), `--extract-audio` with `--audio-format` and `--audio-quality`, `--remux-video`, `--recode-video`, `--embed-metadata` and `--embed-chapters`, `--keep-video`, `--no-post-overwrites`, `--fixup` and `--postprocessor-args`. New status `MMRL_ERR_POSTPROCESS`. ABI version 7, library version 0.6.0.
- ffmpeg and ffprobe are found on `PATH` or through `ffmpeg_location` and run as programs, with their output read and a hook that can stop them; MMRL does not link ffmpeg. Avconv is not supported, as in current yt-dlp.
- Checked against yt-dlp: 86 generated cases run yt-dlp's postprocessors with a fake ffmpeg and compare the command lines, logs, info changes, metadata files and files left on disk, plus yt-dlp's helpers for quoting, argument lists, format mappings, versions and file extensions. The download tests merge, extract and remux real media when ffmpeg is installed.

Known differences from yt-dlp:

- yt-dlp's `--compat-options allow-unsafe-ext` is not offered.
- The chapters file given to ffmpeg has LF line ends on every system; yt-dlp writes CRLF on Windows.
- A file name's extension from the download step is not checked against yt-dlp's list of safe extensions; post-processing checks every extension it writes.

### 6b. Subtitles, thumbnails and the files beside a video (done)

- Selection chooses subtitles as yt-dlp's `process_subtitles` does (`--write-subs`, `--write-auto-subs`, `--all-subs`, `--sub-langs` with regexes and exclusions, `--sub-format`), and sorts thumbnails as yt-dlp does.
- `mmrl_download_selection` writes, before the media and in yt-dlp's order, the description, subtitles, thumbnails, info JSON (`--no-clean-info-json` too) and `.url`, `.webloc` or `.desktop` shortcuts. `--skip-download`, `--no-overwrites`, `-o TYPE:TEMPLATE` and `-P TYPE:PATH` (including `temp:`) work as in yt-dlp, and `mmrl_download_info_json` gives the info dictionary that `--print-json` prints.
- `--convert-subs` (srt, vtt, ass, lrc, and TTML/DFXP through MMRL's own TTML reader) and `--convert-thumbnails` run before the media, as yt-dlp runs them.
- `mmrl_postprocess` adds `--embed-subs`, `--embed-thumbnail` (mp3, mkv/mka attachments, and mp4/m4a/mov through ffmpeg) and `--embed-info-json`, then moves every file to where it belongs, as yt-dlp's MoveFiles does. ABI version 8, library version 0.7.0.
- Checked against yt-dlp: 143 postprocessor cases, 44 file-writing cases, 27 subtitle-choice cases and 8 TTML conversions generated by yt-dlp itself, plus end-to-end tests that convert and embed real subtitles and thumbnails with ffmpeg.

Known differences from yt-dlp:

- Thumbnails can't be embedded in ogg, opus or flac files yet: yt-dlp needs the mutagen Python package for those. MMRL also does not use AtomicParsley; mp4, m4a and mov go through ffmpeg, as yt-dlp does when neither is installed.
- A TTML file that yt-dlp's reader crashes on, or loops forever on (a style whose parent is missing), gives an error or stops; UTF-16 TTML is not decoded, and only ASCII digits are read in times.
- Subtitles delivered as HLS playlists are not downloaded. When a subtitle or thumbnail can't be fetched, the warning has MMRL's own wording.
- Non-ASCII host names in internet shortcuts are case-folded only for ASCII letters.

### 6c. More post-processing (done)

- `--parse-metadata` and `--replace-in-metadata` run at yt-dlp's stages (pre-process, after filter, before and after download, post-process, after move, after video), with MMRL's own reader for Python's regular expression syntax.
- `--remove-chapters` (by title regex or time range), SponsorBlock (`--sponsorblock-mark`, `--sponsorblock-remove`, `--sponsorblock-chapter-title`, `--sponsorblock-api`), `--force-keyframes-at-cuts` and `--split-chapters` with the `chapter:` output template. Cut files keep their `.uncut` original only when the video is kept.
- `--xattrs` writes yt-dlp's attributes (extended attributes on Linux and macOS, alternate data streams on Windows).
- `--write-comments`: an adapter returns comments from a new `comments` function; MMRL checks every field and adds `comments` and `comment_count`.
- Checked against yt-dlp: 123 generated metadata cases, 1,603 chapter and SponsorBlock checks of yt-dlp's own cutting and naming code, and end-to-end tests that cut and split a real video with ffmpeg.
- `--concat-playlist` moves to milestone 7, because it needs the CLI's playlist handling, and live chat to milestone 9, because it is downloaded by site-specific code. `--exec` comes with the CLI, which owns running commands.

Known differences from yt-dlp:

- The regular expression reader has no lookbehind or possessive quantifiers, `\w` and `\d` match ASCII only, and errors are worded by MMRL. Fields a pre-process rule changes on formats do not change format selection, and the `playlist` stage runs with the CLI.
- SponsorBlock categories are sent in the order given, and an HTTP error from the SponsorBlock API is reported without its reason phrase.
- `--xattrs` does not fall back to the `setfattr` or `xattr` programs on systems without the system call.

### 7. The `mmrl` command (done)

Milestone 7 comes in five parts.

#### 7a. Options and configuration files (done)

- An `mmrl` program that takes every yt-dlp option, under the same names, with the same defaults, aliases (`--alias`), `--no-` forms and abbreviations.
- Configuration files in yt-dlp's order (portable, home, user, system), named `mmrl.conf` (for example `~/.config/mmrl/mmrl.conf`, `%APPDATA%\mmrl\mmrl.conf`, `/etc/mmrl/mmrl.conf`), plus `--config-locations`, `--ignore-config` and `-a` batch files.
- yt-dlp's checks on every option, with its error messages and warnings: retries, sleep intervals, sizes, dates, output and print templates, chapters and download ranges, cookies from a browser, playlist items, post-processor arguments and the conflicts between options.
- The same settings yt-dlp hands to its downloader, and the same post-processor list, in the same order.
- Checked against yt-dlp: 688 command lines run through yt-dlp's own parser, compared setting by setting (674 checked; the rest print help or the version, or prompt for a password).
- The program reads and checks the options; 7b runs the downloads.

Known differences from yt-dlp:

- `--xff` takes only `default` and `never`, and `--geo-bypass-country` and `--geo-bypass-ip-block` are refused, because MMRL does not forge location headers. `--ap-mso` (TV provider sign-in) is refused for now. `--impersonate` is read and checked, but nothing impersonates a browser yet.
- `-U` and `--update-to` are accepted, but MMRL does not update itself; update it the way you installed it.
- The help text is MMRL's own, and error messages that come from Python itself (regular expressions, string formats) are worded by MMRL.

#### 7b. Running downloads (done)

- `mmrl URL...` runs yt-dlp's download loop on the library: discovery, playlists (`-I`, `--playlist-start`/`--playlist-end`, `--playlist-reverse`, `--playlist-random`, `--lazy-playlist`, `--flat-playlist`, `--skip-playlist-after-errors`), format selection, download, post-processing and moving the files.
- The filters, in yt-dlp's order and with its messages: `--match-filters` and `--break-match-filters` (yt-dlp's filter language, including the interactive `-`), `--match-title`, `--reject-title`, `--date`/`--datebefore`/`--dateafter`, `--min-views`/`--max-views` and `--age-limit`.
- The download archive (`--download-archive`, `--force-write-archive`, `--break-on-existing`, `--break-per-input`), `--max-downloads`, `--abort-on-error` and yt-dlp's exit statuses (1 when something failed, 101 when a run was stopped early).
- Printing: `--print`, `--print-to-file` and their stages (`pre_process`, `after_filter`, `video`, `post_process`, `after_move`, `after_video`, `playlist`), the `--get-*` options, `-j`/`-J`, `-s` and `--skip-download`.
- Progress lines as yt-dlp prints them: on a terminal or not, `--newline`, `--no-progress`, `--progress-template`, `--progress-delta`, `-q`, `--no-warnings` and `--verbose`; `--sleep-interval` and `--max-sleep-interval`.
- `--parse-metadata` and `--replace-in-metadata` at every stage, SponsorBlock, chapters, subtitles, thumbnails and every post-processor option from milestones 6 to 6d.
- The program finds adapters in `MMRL_ADAPTER_DIR`, or in an `adapters` folder next to it.
- The info JSON gained what yt-dlp adds to every video: `display_id`, `fulltitle`, `release_year`, `_has_drm`, `playlist` and `playlist_index` outside a playlist, `vbr` and `abr` filled in from `tbr`, and flat playlist entries with `_type`, `url` and `ie_key`. `webpage_url_domain` keeps the port, `filesize_approx` counts kilobits of 1000 bits, a whole-number `duration` stays whole, and `requested_downloads` leaves out what the video already says, all as in yt-dlp.
- Checked against yt-dlp: 67 command lines run by yt-dlp and by `mmrl` against the same test site (a Lua adapter here, a matching yt-dlp plugin there), comparing the exit status, standard output, standard error and the files left behind.

Known differences from yt-dlp:

- Extractor messages such as `[generic] clip: Downloading webpage` are not printed, and an adapter's error is worded by MMRL.
- The generic adapter makes one result for a page with several HTML5 videos, where yt-dlp makes a playlist (milestone 9).
- `-j` and `-J` leave out yt-dlp's private `__` fields. Keys come in MMRL's order, since Lua tables keep none.
- With several `--match-filters`, the skip message lists them in the order given; yt-dlp keeps them in a set and lists them in no fixed order.
- `--lazy-playlist` prints and numbers as yt-dlp does, but MMRL still reads the playlist's pages before it starts.
- `--sleep-requests` is not applied (milestone 9, with the extractor messages).

#### 7c. The rest of the command (done)

- Listing as yt-dlp prints it: `-F`, `--list-subs` and `--list-thumbnails`, with the same tables, column widths and messages, and the old layout of `--list-formats-old`.
- `--exec` at every stage (`pre_process`, `after_filter`, `video`, `before_dl`, `post_process`, `after_move`, `after_video`, `playlist`), with yt-dlp's template fields, `{}` and quoting, and its messages when a command fails.
- Playlist files: `--write-info-json`, `--write-description` and `--write-thumbnail` for a playlist, with `--write-playlist-metafiles`, `--no-write-playlist-metafiles` and `--clean-info-json`, under the `pl_infojson`, `pl_description` and `pl_thumbnail` templates. A whole-number bitrate stays whole in the info JSON, as in yt-dlp.
- `--concat-playlist` joins a playlist's videos into one file with ffmpeg's concat demuxer, named by the `pl_video` template, with yt-dlp's checks: one format per video, every video downloaded, and the same streams and codecs in each.
- [docs/options.md](options.md): every yt-dlp option and MMRL's status for it, made from yt-dlp's own parser by `tests/tools/gen_options_doc.py`.
- Checked against yt-dlp: 113 command lines run by yt-dlp and by `mmrl` against the same test site, and 15 more joining cases run through both post-processors with a stand-in ffmpeg.

Known differences from yt-dlp:

- The `post_process` stage of `--exec` runs after MMRL has moved the file, and `before_dl` runs before the files beside the video are written; yt-dlp does both the other way round.

#### 7d. Retries, waits and file details (done)

- `--retry-sleep` for `http` and `fragment` retries (a number, `linear=` or `exp=`), with yt-dlp's messages: `[download] Got error: HTTP Error 503: Service Unavailable. Retrying (1/10)...`, `Sleeping 0.50 seconds ...` and `Giving up after 10 retries`. Like yt-dlp, a fragment is retried first by the HTTP downloader (server errors and failed connections, `-R`) and then by the fragment downloader (other errors, `--fragment-retries`), and only server errors (5xx) are retried for a plain download.
- The fragment downloaders print what yt-dlp prints: `[hlsnative] Downloading m3u8 manifest`, `Total fragments: N`, the destination before the first fragment, `fragment not found; Skipping fragment N ...` and `fragment N not found, unable to continue`. The `.ytdl` state file is written in yt-dlp's own format, so either program can resume the other's download.
- `--keep-fragments` leaves each fragment beside the download as `NAME.part-FragN`, as it came from the server.
- `--sleep-subtitles` waits before each subtitle download. Subtitles are now downloaded as yt-dlp downloads them, with a destination line, progress, resuming (`Resuming download at byte N`) and `--mtime`.
- `--trim-filenames` shortens file names as yt-dlp does, counting characters and keeping up to two extensions.
- `--mtime` (and `--compat-options mtime-by-default`) gives each file the time in the server's `Last-Modified` header, read as yt-dlp reads it; fragmented downloads take the newest fragment's time.
- A new library error, `MMRL_ERR_DOWNLOAD`, and log level, `MMRL_LOG_ERROR`, carry the downloader's own error messages.
- Checked against yt-dlp: 135 command lines run by yt-dlp and by `mmrl` against the same test site, which now also serves subtitles and images, fails some requests on purpose and serves an HLS stream; and 25 `Last-Modified` dates read by yt-dlp's own date code.

Known differences from yt-dlp:

- A failed connection's message is worded by MMRL's transport, not Python's.
- `--retry-sleep` for `extractor` is read and checked, but those retries come later.
- `--sleep-requests` moves to milestone 9, with the extractor messages it goes with.

#### 7e. The remaining downloader options (done)

Done, checked against yt-dlp's own output:

- `-N`/`--concurrent-fragments`: HLS, DASH and ISM fragments are fetched at once, written in order.
- `--test`: only the start of each file is downloaded (10241 bytes, or the first fragment of a stream).
- `--min-filesize` and `--max-filesize` give up on a file outside the limits, with yt-dlp's messages.
- `--check-formats`, `--check-all-formats` and `--no-check-formats`: formats are test-downloaded while choosing them, failures are skipped, and with `--check-all-formats` the thumbnails are checked too. The test files go in the `temp` path. Also in the C API as `check_formats` in `mmrl_select_options` and `mmrl_check_all_formats`.

- `--file-access-retries`: opening and renaming a file is tried again when the system refuses it, with yt-dlp's messages and Python's wording of the error. A folder that can't be made gives yt-dlp's "Unable to create directory" error.
- `--throttled-rate`: a plain download whose average speed stays below the limit for 3 seconds stops, keeps its part file, and the video is found again and its download tried again, with yt-dlp's warning. Also in the C API as `throttled_rate`, which stops with `MMRL_ERR_THROTTLED`. Fragments of HLS and DASH streams are checked one by one, as yt-dlp does.
- `--hls-use-mpegts` and `--no-hls-use-mpegts`: an HLS download kept as MPEG-TS is not fixed up, and without either option a live stream is, as in yt-dlp. Also in the C API as `hls_use_mpegts` in `mmrl_postprocess_options`.
- `--ignore-dynamic-mpd`: a live ("dynamic") DASH manifest gives no formats, as in yt-dlp. Also in the C API as `ignore_dynamic_mpd` in `mmrl_config`, which `mmrl.mpd_formats` follows.
- `--hls-split-discontinuity`: an HLS playlist gives one format for each part between `#EXT-X-DISCONTINUITY` tags, with yt-dlp's format ids and `format_index`, and only that part is downloaded. `mmrl.m3u8_formats` reads the media playlists a master playlist names to count their parts, as yt-dlp does. Also in the C API as `hls_split_discontinuity` in `mmrl_config`. Adapters can set `format_index` on an HLS format themselves.
- The HLS downloader's "Total fragments" counts every media segment of the playlist, as yt-dlp's does.
- `--color` and `--no-colors`: messages, progress lines and the `-F`, `--list-thumbnails` and `--list-subs` tables are colored as yt-dlp colors them, for each of stdout and stderr, with `auto`, `always`, `never`, `no_color` and the `-tty` forms, `NO_COLOR` and `TERM=dumb`. On Windows, colors need a console that takes them.
- `--encoding`: output is written in UTF-8, ASCII, Latin-1 or Windows-1252, leaving out what the encoding can't write, as yt-dlp does. The tables fall back to yt-dlp's ASCII lines when the encoding has no box-drawing characters.
- `--console-title`: the terminal's title shows the download's progress, and the title is saved and put back, with yt-dlp's terminal codes. On Windows the console's title is set.
- `--bidi-workaround`: messages go through `bidiv` or `fribidi`, as in yt-dlp, with its warning when neither is found.
- `--id` gives yt-dlp's warning to use `-o` instead. Old option names now give yt-dlp's "Deprecated Feature:" message, once each, and a usage error starts with a blank line, as in yt-dlp.
- `--buffer-size` and `--no-resize-buffer` are read and checked; mmrl reads in blocks of its own size, which changes nothing you can see.
- `--wait-for-video`: a video with no formats yet, such as a live stream that hasn't started, is waited for (until its release time, within the limits given) and then discovered again, with yt-dlp's messages; Ctrl+C tries again at once. Also in the C API as `keep_videos_without_media` in `mmrl_config` (ABI 13), which keeps such a video as a result instead of failing with `MMRL_ERR_NO_MEDIA`. A video with no formats now gives yt-dlp's "No video formats found!" error.
- `--print-traffic`: each request and response is printed as Python's http.client prints it for yt-dlp (`send: b'GET ...'`, `reply: 'HTTP/1.1 200 OK\r\n'`, `header: Name: value`). Also in the C API as `traffic` and `traffic_user_data` in `mmrl_config` (ABI 14), for the built-in transport.
- `--download-sections`: chapters matching a regex and time ranges (with `*`, `inf` and negative times counted from the end) are each downloaded as their own file with ffmpeg, cut as yt-dlp's FFmpegFD cuts them (`-ss`, `-t` and `-c copy`, or re-encoded with `--force-keyframes-at-cuts`), with `section_start`, `section_end`, `section_title` and `section_number` for the output template and yt-dlp's messages. A video whose adapter sets `section_start` or `section_end`, such as a clip, is cut the same way. Also in the C API: `hls_use_mpegts`, `ffmpeg_log_level` and `force_keyframes_at_cuts` in `mmrl_download_options` (ABI 15).
- `--downloader` and `--downloader-args`, `--hls-prefer-native` and `--hls-prefer-ffmpeg`: each stream gets the downloader yt-dlp would pick. ffmpeg downloads what it is named for (by protocol, or `default`), HLS with `--hls-prefer-ffmpeg`, and live HLS and live DASH streams. Streams that all go to ffmpeg are read in one ffmpeg run, so nothing is left to merge. Arguments for `ffmpeg`, `ffmpeg_i1`, `ffmpeg_i`, `ffmpeg_o1` and `ffmpeg_o` go where yt-dlp puts them. `--download-sections` can now cut DASH formats too. Also in the C API: `downloaders`, `downloader_args` and `hls_prefer_native` in `mmrl_download_options`, and `external` in `mmrl_progress`, set while ffmpeg runs (ABI 16).
- External downloaders: `--downloader aria2c`, `curl`, `wget`, `axel` or `httpie` (or a path to one) downloads plain HTTP formats with that program, given the arguments yt-dlp gives it (rate limit, retries, `--no-continue`, `--no-progress`, `--mtime`, the proxy and `--downloader-args`), and with yt-dlp's "Writing temporary cookies file" message for wget and aria2c. A program that isn't installed is passed over, as in yt-dlp. Also in the C API: `no_progress` and `update_time` in `mmrl_download_options` (ABI 17).

Known differences from yt-dlp:

- `--print-traffic` leaves out yt-dlp's `director:` lines, which name its Python request handlers.
- When ffmpeg downloads, its own messages show only with `-v`. It gets the format's `http_headers` (milestone 8d), but `--proxy` is not passed to it.
- `--download-sections` can't cut Smooth Streaming formats or one part of an HLS playlist, which give "This format cannot be partially downloaded". Such a stream also stays with mmrl's own downloader when ffmpeg would otherwise be picked.
- An external downloader's own messages show only with `-v`. It gets the format's `http_headers` (milestone 8d) and its cookies (milestone 8c). aria2c is always told `--check-certificate=true` and curl never `--insecure`, and none of them is given `--source-address`, as mmrl doesn't act on those options yet.
- A live stream that yt-dlp gives to ffmpeg is downloaded by mmrl's own downloader, with a warning, when ffmpeg is not installed; yt-dlp stops with an error. Ctrl+C during a live ffmpeg download stops mmrl, where yt-dlp keeps what was downloaded.
- mmrl's HLS downloader refuses SAMPLE-AES streams, where yt-dlp hands them to ffmpeg. An adapter's `m3u8` formats are treated as `m3u8_native`, so they go to ffmpeg only when picked as above.
- A host can stop an ffmpeg download from its progress callback, which hears of the part file's size while ffmpeg runs; the `mmrl` command shows nothing then, as yt-dlp.
- yt-dlp adds a request to report a bug to its "No video formats found!" error; mmrl leaves it out, since the adapter, not mmrl, found no formats.
- With `--no-continue`, yt-dlp adds a fragmented download to the end of a part file left from an earlier try, so the file holds the old fragments twice. mmrl starts the part file over.


### 8. Authentication and cookies (in progress)

#### 8a. Cookie jar and cookie files (done)

- Every instance keeps the cookies servers set and sends them back, as yt-dlp's cookiejar does (Python's http.cookiejar rules for domains, paths, ports, secure cookies, expiry and the order of the Cookie header). A request that has its own Cookie header gets nothing from the jar.
- Redirects are followed one request at a time, as yt-dlp's redirect handler follows them: the cookies are worked out again for each hop, 303 (and 301 or 302 after a POST) turns the request into a GET without its body, `Authorization` is dropped on a redirect to another site, and a redirect loop stops after the same limits as urllib. `--print-traffic` now shows every request of a redirect chain on both transports.
- `--cookies FILE`: a Netscape cookie file is read when the cookies are first needed and written back when the run ends, as yt-dlp does, with its warnings for lines it skips and its errors for files that aren't cookie files (printed twice, as in yt-dlp, which reads the file again to save it). A file that doesn't exist yet is created.
- In the C API (ABI 18): `mmrl_load_cookies`, `mmrl_set_cookie_file`, `mmrl_save_cookies` and the status `MMRL_ERR_COOKIES`.
- Checked against yt-dlp: 78 cookie checks generated by Python's cookiejar (headers, Set-Cookie parsing, dates, loading and saving), and 4 `--cookies` runs of the command.

Known differences from yt-dlp:

- A cookie file says it was generated by MMRL.
- A cookie file that breaks one of http.cookiejar's internal checks gives the same error message, without the Python traceback yt-dlp prints with it.

#### 8b. Signing in (done)

- Adapters sign in as yt-dlp's extractors do: one with a `netrc_machine` and a `login` function is given the username and password once per instance, before its first discovery, and tries again after a failed sign-in. One without them warns that it can't sign in when given a username.
- `-u`/`--username`, `-p`/`--password`, `-2`/`--twofactor`, `-n`/`--netrc`, `--netrc-location`, `--netrc-cmd` and `--video-password` act as in yt-dlp, with its messages: "Executing command", "No authenticators for", "Failed to parse .netrc" and the login hints.
- A `.netrc` reader that follows Python's netrc module rule for rule, its error messages and line numbers included.
- For adapters: `netrc_machine`, `login`, and the functions `mmrl.report`, `mmrl.warn`, `mmrl.debug`, `mmrl.fail`, `mmrl.login_info`, `mmrl.twofactor`, `mmrl.video_password` and `mmrl.login_hint`.
- In the C API (ABI 19): `mmrl_set_log`, `mmrl_login_options`, `mmrl_set_login` and `mmrl_initialize`.
- Checked against yt-dlp: 430 `.netrc` files parsed by Python's netrc module, and 17 runs of the command against a test site that needs signing in.

Known differences from yt-dlp:

- A `.netrc` file that is not UTF-8 is not read in the locale's encoding, and `~user` in `--netrc-location` is not expanded.

#### 8c. Cookies for each format and for other programs (done)

- Each format gets yt-dlp's `cookies` field: the jar's cookies for its URL, each as `name=value` with `Domain`, `Path`, `Secure`, `Expires` and `Version`, and the value quoted as Python's `http.cookies` quotes it. It shows in `-j`, `--print` and info JSON files, and through `mmrl_selection_json` and `mmrl_sorted_formats_json`.
- ffmpeg is given `-cookies` for each HTTP input. External downloaders get the cookies as yt-dlp gives them: curl reads the cookie lines on its input (or from `/dev/fd/0`), wget and aria2c load the `--cookies` file, written first, or a temporary file, and axel and httpie get the `Cookie` header (axel with `--max-redirect=0`).
- As in yt-dlp, writing a cookie file gives session cookies an expiry of 0, after which they are no longer sent.
- Checked against yt-dlp: the `cookies` field for every case of the cookie checks (114 in all), and 5 more runs of the command (229 in all) against the test site, whose sign-in now sets a session cookie.

#### 8d. Request headers (done)

- Every request carries yt-dlp's default headers (a browser User-Agent, `Accept`, `Accept-Language` and `Sec-Fetch-Mode`) with `--add-header`, `--user-agent` and `--referer` over them, unless the request sets the same header itself. Hosts set them with `mmrl_set_http_headers`.
- Adapters can give a video or a single format its own `http_headers`. As in yt-dlp, a format with none takes the video's.
- Each format gets yt-dlp's `http_headers` field: the default headers with its own over them, names title-cased, without a `Cookie` header. It shows in `-j`, `--print` and info JSON files, and the native downloader, ffmpeg and the external downloaders send it.
- MMRL names one recent Chrome for its User-Agent, where yt-dlp picks one at random. A `Cookie` given with `--add-header` is not taken into the jar as yt-dlp does (deprecated there); MMRL warns and leaves it out.
- Checked against yt-dlp: `http_headers` is now compared in every run's JSON, and 7 more runs against the test site, whose server checks a format's headers before it serves the file and echoes the headers a page request carries.

#### 8e. Cookies from Firefox and Safari (done)

- `--cookies-from-browser firefox[:PROFILE][::CONTAINER]` reads Firefox's `cookies.sqlite`: from a profile folder, a profile name, or the newest profile in Firefox's own folders, with yt-dlp's choice of database and its messages. A container picks the cookies of one Firefox container by its name in `containers.json`, and `none` the cookies outside every container. Expiries in milliseconds (Firefox 142 and later) are read as yt-dlp reads them.
- `--cookies-from-browser safari[:FILE]` reads Safari's `Cookies.binarycookies` on macOS, as yt-dlp does.
- MMRL reads the database with its own read-only SQLite file reader, so it needs no SQLite library. The cookies are read when first needed, before the `--cookies` file, whose cookies win, and both are saved back to the `--cookies` file when the run ends.
- In the C API (ABI 21): `mmrl_set_browser_cookies`.
- Checked against yt-dlp and Python's `sqlite3`: 16 databases read cell by cell (pages of 512 to 65536 bytes, overflow pages, UTF-16, altered tables, broken files), 20 Firefox and Safari cookie stores read through yt-dlp's own functions, Firefox's default folders on Linux, and 10 more runs of the command (253 in all) against the test site.

Known differences from yt-dlp:

- No progress bar while the cookies load. Firefox profiles with the same change time are taken in name order.
- A `containers.json` that is not valid JSON fails with a different message. Tables declared `WITHOUT ROWID` cannot be read; Firefox does not use them.

#### 8f. Cookies from the Chromium browsers (done)

- `--cookies-from-browser BROWSER[+KEYRING][:PROFILE]` now reads Chrome, Chromium, Edge, Brave, Opera, Vivaldi and Whale: from a profile folder, a profile name, or the browser's own folders on Linux, macOS and Windows, with yt-dlp's choice of the newest `Cookies` database and its messages.
- The cookie values are decrypted as yt-dlp decrypts them: AES-CBC with the `v10` and `v11` keys on Linux, the keychain password from `security` on macOS, and on Windows the AES-GCM key in `Local State`, unwrapped with DPAPI (`CryptUnprotectData`), or DPAPI alone for old values. The 32-byte domain hash that newer databases put before each value is removed.
- Linux keyrings: `KWALLET`, `KWALLET5` and `KWALLET6` through `dbus-send` and `kwallet-query`, `GNOMEKEYRING` through `secret-tool`, and `BASICTEXT`. With no keyring named, MMRL picks one from the desktop as yt-dlp does.
- MMRL has its own SHA-1, HMAC, PBKDF2 and AES-GCM, so it needs no crypto library. Only the Windows build links the system's `crypt32` for DPAPI.
- Checked against yt-dlp: 68 Chromium cookie stores read through yt-dlp's own functions on all three systems (keyrings, broken keys and values, bad `Local State` files, profile paths), with the same messages and counts, plus unit checks of the hashes and ciphers against Python, and a real DPAPI round trip on Windows.

Known differences from yt-dlp:

- The GNOME keyring is read with `secret-tool`, where yt-dlp uses the `secretstorage` Python module. The messages when it is missing name `secret-tool`.
- On macOS, values that are neither encrypted nor `v10` are kept as text.
- Profile folders are searched in name order, where yt-dlp follows the order the file system lists them in.
- A `Local State` file that is not valid JSON fails with a different message.

#### 8g. Certificates and the source address (done)

- `--no-check-certificate` accepts any server certificate. As in yt-dlp, connections use TLS 1.2 or later.
- `--client-certificate`, `--client-certificate-key` and `--client-certificate-password` give the server a client certificate: a PEM file with its key, or a key file of its own, encrypted or not. A certificate that cannot be loaded fails with yt-dlp's "Unable to load client certificate".
- `--source-address`, `-4` and `-6` connect from that address, and only server addresses of its family are tried, as yt-dlp's `create_connection` tries them.
- curl, wget and aria2c are given these settings with yt-dlp's arguments (`--interface`, `--bind-address`, `--insecure`, `--no-check-certificate`, `--check-certificate=false`).
- In the C API (ABI 22): `no_check_certificate`, `source_address`, `client_certificate`, `client_certificate_key` and `client_certificate_password` in `mmrl_config`.
- Checked against yt-dlp: 11 runs of both against local HTTPS servers with a self-signed certificate and with a required client certificate (each one succeeds or fails as yt-dlp does), and new transport and downloader checks for the source address and the arguments.

Known differences from yt-dlp:

- The Windows build (WinHTTP) cannot choose the source address, so `--source-address`, `-4` and `-6` stop with an error there. On Windows a client certificate is a PKCS#12 (`.pfx`) file, or a PEM certificate installed with its key in your Personal certificate store; a separate key file cannot be used.
- A missing certificate file fails with "Unable to load client certificate", where yt-dlp reports an unexpected FileNotFoundError, and only on an https request. Connection errors keep libcurl's or Windows' wording.

#### 8h. file: and data: URLs (done)

- `--enable-file-urls` reads `file:` URLs from this computer (`file:///path`, `file:/path` and `file://localhost/path`), as yt-dlp: the same Content-Type (Python's file types, then the Windows registry or the system's `mime.types` files), Content-Length and Last-Modified, and the same errors for a missing file, a directory and another host. Without it a `file:` URL fails with yt-dlp's message, naming mmrl.
- `data:` URLs are always read, plain or base64, with yt-dlp's default type and errors.
- Both work as a page, a direct media link, a manifest, a fragment and a download, with any transport or fetch callback. A server cannot redirect to them. ffmpeg is given `-protocol_whitelist` and yt-dlp's rewritten `file:` path; curl, wget and aria2c are not used for them, as yt-dlp.
- In the C API (ABI 23): `enable_file_urls` in `mmrl_config`. Lua adapters can fetch and resolve these URLs.
- Checked against yt-dlp: 128 vectors generated by yt-dlp's own `urlopen` (headers, bodies, errors and final URLs), JSON output and downloads of both kinds of URL, and the ffmpeg command line for a `file:` playlist.

Known differences from yt-dlp:

- Only an empty host, `localhost` and `127.0.0.1` count as this computer; yt-dlp also takes the computer's own host name.
- `original_url` is written as `file:///path` when the input was `file:/path`.
- mmrl downloads a native HLS playlist from a `file:` URL, where yt-dlp stops with an error.

#### Still to come in milestone 8

- `--legacy-server-connect`: libcurl and WinHTTP have no portable switch for it, so it waits for a way to reach OpenSSL's setting.
- `--geo-verification-proxy` is used by site adapters, so it comes with milestone 9.

### 9. Site coverage and updates (in progress)

#### 9a. Site adapters ship with mmrl, checked by replay (done)

- The `adapters` folder is copied beside the library and the `mmrl` command when they are built, and the command loads it by default, as before (`MMRL_ADAPTER_DIR` still points it elsewhere).
- A replay check for sites: each case in `tests/fixtures/sites/` holds the site's recorded answers. `tests/tools/gen_site_vectors.py` gives them to yt-dlp, by replacing its `urlopen`, and records its output, exit status and requests; `mmrl_site_test` gives the same answers to the `mmrl` command through its fetch callback and compares the two. No test reaches a real site.
- The first adapter: Streamable (videos, embed links, share links, a video still processing, a missing video), matching yt-dlp in 8 of 8 cases, including `-F` and `--print`.
- For adapters: a name can use capitals and `:`, as yt-dlp's extractor names (`Streamable`, `youtube:tab`), and an optional `key` gives the `extractor_key`. Timestamps may have a fraction, as yt-dlp keeps them. `mmrl.parse_codecs` reads a codecs string, and `mmrl.fetch` takes a `note` and `video_id`, so a failed request ends with yt-dlp's message.
- `duration_string` is now written as yt-dlp writes it: `12` under a minute, `1:05` under an hour.

Known differences from yt-dlp:

- yt-dlp writes `null` for the fields a site leaves empty; mmrl leaves those fields out. The replay check treats them as the same.
- Lua tables do not keep the order of a JSON object, so an adapter that lists a site's files sorts them by name.
- mmrl reads an unknown codec as yt-dlp does but does not print yt-dlp's "Unknown codec" warning.

#### 9b. Python's regular expressions for adapters (done)

- yt-dlp's extractors find what they need in pages with Python's `re`. Adapters now get the same language through `mmrl.re_search`, `re_match`, `re_fullmatch`, `re_findall`, `re_gmatch`, `re_sub`, `re_split` and `re_escape`, so a pattern can be copied from an extractor as it is. See [Regular expressions](lua-adapters.md#regular-expressions).
- The engine is mmrl's own (`src/regex.cpp`): Python's syntax and error messages, lookbehind, backreferences, atomic groups, possessive repeats, conditionals and inline flags, matched a code point at a time with Python's Unicode classes and case matching. It keeps its own stack, so a long page cannot overflow the program's stack, and a step limit ends a pattern that would take too long.
- Checked against Python 3.13's `re` on 6,178 cases, handwritten and generated (`tests/tools/gen_regex_vectors.py`): which patterns are refused and why, every match `finditer` finds with all its groups, `match`, `fullmatch` and `sub`. All match.

Known differences from Python's `re`:

- `\N{name}` escapes are refused.
- A match past 50 million steps, or 8 million saved places to go back to, ends with `MMRL_ERR_LIMIT`; a repeat count above 100,000 is refused.
- The Unicode tables are those of Python 3.13 whatever Python yt-dlp runs on.

#### 9c. yt-dlp's page helpers for adapters (done)

- Adapters get the helpers yt-dlp's extractors use to read pages, under the same names: `search_regex`, `html_search_regex`, the Open Graph readers, `html_search_meta`, `html_extract_title` and `search_json`, and the readers for numbers, counts, sizes, durations and dates (`int_or_none`, `parse_count`, `parse_filesize`, `parse_duration`, `unified_strdate`, `unified_timestamp`, `parse_iso8601` and the rest). See [Page helpers](lua-adapters.md#page-helpers).
- Dates are read with yt-dlp's own list of formats and its time zone rules, with an `strptime` and an RFC 2822 reader of mmrl's own; numbers as Python's `int()` and `float()` read them.
- `mmrl.html_unescape` now knows all 2,125 HTML5 named references, and `mmrl.json_decode` takes `ignore_extra` and `strict` as yt-dlp's `_search_json` reads JSON.
- Checked against yt-dlp 2026.12.12 on 5,778 cases, handwritten and generated (`tests/tools/gen_helper_vectors.py`). All match.

Known differences from yt-dlp are listed under [Page helpers](lua-adapters.md#page-helpers).

#### 9d. TED, and adapters that share a host (done)

- An adapter can list `urls`, yt-dlp's `_VALID_URL` patterns, so several adapters can share one host and each takes only its own URLs. See [An adapter file](lua-adapters.md#an-adapter-file).
- Adapters for ted.com: talks (`TedTalk`), embedded players (`TedEmbed`), playlists (`TedPlaylist`) and series, by season too (`TedSeries`). They read the page's Next.js data, as yt-dlp does, with `mmrl.search_nextjs_data`.
- An error from a page an adapter cannot read now ends with yt-dlp's note asking for a bug report (`mmrl.fail` with `expected = false`), pointing to mmrl's issue tracker.
- Formats now get yt-dlp's audio codec from the file type (`aac`, `opus`, `mp3`, `flac`, `vorbis`) when the site gives none, and formats from an HLS manifest say `has_drm: false`, as yt-dlp's do.
- Checked by replay against yt-dlp 2026.12.12 on 11 TED cases. All match.

Known differences from yt-dlp: TED's RTMP streams are left out, since mmrl reads only http(s) media.

#### 9e. yt-dlp's HTML element helpers for adapters (done)

- Adapters get `extract_attributes` and the `get_element_*` helpers (by tag, attribute, class and id), which many of yt-dlp's extractors use to pick parts out of a page. See [Page helpers](lua-adapters.md#page-helpers).
- They read markup with a tokenizer of mmrl's own that follows Python 3.13's `html.parser`: how it reads tags, attributes, comments and the text inside `script`, `style` and their kin, how it reads character references in attribute values, which text it keeps back for the next piece, and Python's lowercase rules for names.
- Checked against yt-dlp 2026.12.12 on 1,217 cases, handwritten and generated (`tests/tools/gen_element_vectors.py`): values and errors. All match.

Known differences from yt-dlp are listed under [Page helpers](lua-adapters.md#page-helpers).

#### 9f. URL helpers for adapters (done)

- Adapters get yt-dlp's URL helpers under the same names (`urljoin`, `parse_qs`, `update_url_query`, `update_url`, `url_basename`, `base_url`, `sanitize_url` and `proto_relative_url`), with `str_or_none`, `join_nonempty`, `format_field` and `strftime_or_none`. See [Page helpers](lua-adapters.md#page-helpers).
- Under them, `mmrl.urllib` is Python's `urllib.parse`: `urlsplit`, `urlparse`, their inverses, `urljoin`, `quote`, `unquote` and their `_plus` forms, `parse_qsl`, `parse_qs` and `urlencode`, with Python's checks of bracketed hosts and its errors.
- Checked against Python 3.13 and yt-dlp 2026.12.12 on 2,110 cases, handwritten and generated (`tests/tools/gen_url_vectors.py`). All match.

Known differences are listed under [Page helpers](lua-adapters.md#page-helpers).

#### 9g. Bandcamp adapters (done)

- Adapters for Bandcamp tracks (with the free downloads a track offers), albums, Bandcamp Weekly shows and artist pages, written after yt-dlp's `bandcamp.py`.
- Adapters gain what those needed: non-fatal fetches (`fatal = false`), warnings that ask for a report, `mmrl.keys` for walking JSON objects in their order, and `ie` on `"url"` results. Results gain `track_id`, `episode_id`, `season_id`, `album_type` and the list fields `artists`, `album_artists`, `composers`, `creators` and `genres`, which MMRL fills from the one-value fields as yt-dlp does, and yt-dlp's generic title for an untitled video.
- Checked by replay against yt-dlp 2026.12.12 on 19 Bandcamp cases (`tests/fixtures/sites/bandcamp.json`): JSON, printed fields, warnings, errors and the requests made. All 38 site cases match.

A page that answers with a "Client Challenge" needs browser impersonation, which mmrl does not do; it fails with yt-dlp's own message for that case.

#### 9h. Reddit adapter (done)

- An adapter for Reddit posts, written after yt-dlp's `reddit.py`: video hosted on Reddit with its HLS and DASH formats and subtitles, crossposts, galleries of videos in a text post, and posts that link to another site, which that site's adapter reads with the post's title, counts and thumbnails over it. Private and quarantined subreddits, and an API that will not answer, end with yt-dlp's messages.
- Adapters gain what Reddit needed: an `initialize` function, cookies (`mmrl.get_cookies`, `mmrl.set_cookie`), `mmrl.json_encode`, `mmrl.raise_no_formats`, `mmrl.truncate_string`, warnings shown once, `expected_status` and `impersonate` for fetches, `transparent` `"url"` results (yt-dlp's `url_transparent`) and thumbnail headers. DASH formats keep yt-dlp's `manifest_stream_number` and `is_dash_periods`, and `webpage_url_basename` ignores a slash at the end of the path, as yt-dlp's does.
- In the C API (ABI 24): `ignore_no_formats_error` in `mmrl_config`, which the CLI sets for `--ignore-no-formats-error` and `--wait-for-video`. With it, `mmrl.raise_no_formats` warns; without it, the discovery fails.
- Checked by replay against yt-dlp 2026.12.12 on 14 Reddit cases (`tests/fixtures/sites/reddit.json`). All 51 site cases match. The replay generator now keeps the cookies a recorded response sets, as yt-dlp's request handlers do.

Known differences from yt-dlp:

- yt-dlp sends its fallback session request with browser impersonation. mmrl shows the same warning and sends the request as usual.
- When neither manifest has subtitles and the host asks for them, yt-dlp checks for `v.redd.it/<id>/wh_ben_en.vtt`. mmrl does not look for that file yet.

#### 9i. Imgur adapters (done)

- Adapters for Imgur posts, albums and galleries, written after yt-dlp's `imgur.py`: videos and animated images from Imgur's media API with the formats of their `.gifv` page (its `<source>` files, the original GIF and the Twitter card stream), albums as playlists of their videos and animated images, and a gallery of one video as that video with the gallery's title. A plain image, a post with no files and a missing post end with yt-dlp's messages.
- Adapters gain `mmrl.js_to_json`, for the JavaScript objects pages keep in scripts, and `mmrl.mimetype2ext`, both checked against yt-dlp on 387 more helper cases, and a `temp_id` for `mmrl.raise_no_formats`.
- A format without a `format_id` is now numbered as yt-dlp numbers it, by its place in the sorted list (`0`, `1` and so on), in place of `video-1` and `audio-1`. A duration of 0 is dropped, as yt-dlp drops it.
- Checked by replay against yt-dlp 2026.12.12 on 14 Imgur cases (`tests/fixtures/sites/imgur.json`). All 65 site cases match.

#### 9j. Rumble adapters (done)

- Adapters for Rumble, written after yt-dlp's `rumble.py`: embed links read from Rumble's embedJS API (MP4, WebM, audio-only and timeline files, HLS playlists, captions, thumbnails and the live state: live, upcoming, just ended or past), video pages handed to the embed adapter with the page's views, votes, description and start time, and channels and users as playlists of every page of videos.
- Adapters gain `mmrl.ordered`, a table that keeps its keys in the order they are set, and `mmrl.unsupported`, yt-dlp's `UnsupportedError`. Subtitle languages now keep the adapter's order, as yt-dlp keeps the order of its dict.
- Two formats with the same `format_id` are now told apart as yt-dlp does, `<id>-0` and `<id>-1`, in place of an error, and an id that reads as a common extension other than the format's own gets an `f` in front. A live HLS playlist's variants, which have no bitrate in their ids, depend on this.
- Fixed: a `post_live` video showed `was_live` as false. The live status was read through a reference that setting `is_live` could move.
- Checked by replay against yt-dlp 2026.12.12 on 14 Rumble cases (`tests/fixtures/sites/rumble.json`). All 79 site cases match.

Known differences from yt-dlp:

- yt-dlp reads a channel's pages one at a time while it goes through the playlist, so a page that fails partway leaves the videos already listed. mmrl reads every page first, and a failed page ends the discovery.
- A Rumble thumbnail with no address is left out. yt-dlp keeps it with only its size.
- Rumble players embedded on other sites are not found yet: that needs embed detection in the generic adapter.

#### 9k. Dailymotion adapters (done)

- Adapters for Dailymotion, written after yt-dlp's `dailymotion.py`: videos (including `dai.ly`, player, embed and lequipe.fr links) read from Dailymotion's GraphQL and player metadata APIs, with HLS and MP4 formats, subtitles, thumbnails, the live state, counts and the family filter; playlists, user channels and search results as paged playlists. Signing in uses the account's username and password, as yt-dlp does, and a video password is passed to the API.
- A video link that also names a playlist gives the playlist, as yt-dlp does, and just the video with `--no-playlist`.
- Adapters gain `mmrl.no_playlist`, `mmrl.yes_playlist`, `mmrl.age_limit`, `mmrl.age_restricted`, `mmrl.country_name` and `mmrl.geo_restricted`. In the C API (ABI 25): `no_playlist` and `age_limit` in `mmrl_config`, which the CLI sets for `--no-playlist` and `--age-limit`.
- Format ids may now hold `@`, as Dailymotion's `hls-1080@60`. A frame rate an adapter gives as a float, as an HLS manifest's `FRAME-RATE`, is now written as `60.0`, as yt-dlp writes it.
- Checked by replay against yt-dlp 2026.12.12 on 26 Dailymotion cases (`tests/fixtures/sites/dailymotion.json`). All 105 site cases match.

Known differences from yt-dlp:

- When Dailymotion refuses the HLS manifest, yt-dlp retries it with randomized headers and then by impersonating Chrome and Firefox. mmrl does not try to get around a site's blocking, so it reports the same error yt-dlp gives when no impersonation is available. Its first note reads "Downloading m3u8 information" without yt-dlp's "with randomized headers".
- A geo-blocked video is reported as yt-dlp reports it with `--no-geo-bypass`. mmrl never sends a made-up address to get around the block.
- Dailymotion's host list is a fixed set of its country domains, where yt-dlp matches any two- or three-letter one.
- As with Rumble, playlist pages are read before the playlist is listed, so a page that fails ends the discovery.

#### 9l. PeerTube adapters (done)

- Adapters for PeerTube, written after yt-dlp's `peertube.py`: videos on the 1,290 PeerTube instances yt-dlp lists (watch, embed, API and `/w/` short links), read from PeerTube's API, with web and HLS formats, the long description, captions, the live state, counts and a video password; accounts, channels and playlists as paged playlists.
- Results gain `is_live` and `was_live` as fields of their own, worked into `live_status` as yt-dlp does. Dailymotion's off-air videos now match yt-dlp.
- Adapters gain `mmrl.want_subtitles`, so captions are fetched only when subtitles are asked for. In the C API (ABI 26): `want_subtitles` in `mmrl_config`, which the CLI sets for `--write-subs` and `--list-subs`.
- An adapter's own `webpage_url` is kept, an audio rendition keeps `height` 0, and an empty `thumbnail` is kept, as yt-dlp does. An adapter may list up to 4,096 hosts.
- Checked by replay against yt-dlp 2026.12.12 on 18 PeerTube cases (`tests/fixtures/sites/peertube.json`) and a new Dailymotion case. All 124 site cases match.

Known differences from yt-dlp:

- yt-dlp's `peertube:host:id` form and its detection of PeerTube players embedded in other pages are not supported yet.
- One instance in yt-dlp's list has an uppercase host name, which mmrl's host rules refuse, so it is left out.
- As with Rumble, playlist pages are read before the playlist is listed, so a page that fails ends the discovery.

#### 9m. Internet Archive adapter (done)

- An adapter for the Internet Archive, written after yt-dlp's `archiveorg.py`: items on `archive.org/details/...` and `/embed/...` links, with the item's tracks taken from its player and their files and details from the metadata API. One track is a video; several are a playlist, and a link that names a file gives just that track. Formats are sorted with original files first, as yt-dlp sorts them, and reviews become comments.
- Adapters gain `_format_sort_fields`, a format's own `format` text and a thumbnail's `filesize`. A thumbnail id may be any one line of text.
- With `-J`, a playlist's video entries no longer carry `"_type": "video"`, as in yt-dlp.
- Checked by replay against yt-dlp 2026.12.12 on 13 cases (`tests/fixtures/sites/archiveorg.json`). All 137 site cases match.

Known differences from yt-dlp:

- yt-dlp files a track's captions under a field named after the caption's label, not under `subtitles`, and keeps an album file's `disc` as a `discnumber` field. mmrl leaves both out.
- An embed page without a player fails with mmrl's own error; yt-dlp stops with an unhandled parse error.
- yt-dlp's Wayback Machine extractor for archived YouTube videos is not included.
- Numbered format ids follow the default order and `_format_sort_fields`, but not `-S`, `--format-sort-force` or `--prefer-free-formats`, which yt-dlp also applies when numbering.

#### 9n. Odysee (LBRY) adapters (done)

- Adapters for Odysee and LBRY, written after yt-dlp's `lbry.py`: videos, audio and live streams on `odysee.com` and `lbry.tv` links (with `@channel/name`, `name:id`, `$/embed/` and `$/download/` forms), channels, and `$/playlist/` and `$/list/` playlists. They read Odysee's JSON-RPC API, so no site JavaScript runs. A video gets the original upload when Odysee serves one, and its HLS renditions; channels take the `order`, `content`, `duration`, `language` and `fee_amount` filters from the link, 50 entries a page.
- A format's `ext` may be `unknown_video` or `unknown_audio`, yt-dlp's names for a file it cannot name.
- A `"url"` entry in a playlist keeps only the fields the adapter gave, as yt-dlp returns it. Dates, `duration_string` and the other derived fields are added on a copy when a flat entry is printed, as yt-dlp's `_fill_common_fields` does.
- Checked by replay against yt-dlp 2026.12.12 on 16 cases (`tests/fixtures/sites/lbry.json`). All 153 site cases match.

Known differences from yt-dlp:

- `lbry://` links are not taken, since adapters match web hosts.
- A link whose `order` or `duration` is not one Odysee knows fails with mmrl's own error, and a claim the API does not return fails with "Unable to resolve"; yt-dlp stops with an unhandled `KeyError` in both.
- `Content-Disposition` is read for a `filename*` or `filename` value without the full rules of Python's `email` parser.
- A playlist's later pages, asked for in a new session, fetch the playlist's claims again.

#### 9o. BitChute adapters (done)

- Adapters for BitChute, written after yt-dlp's `bitchute.py`: videos on `bitchute.com` and `old.bitchute.com` (`/video/`, `/embed/` and `/torrent/` links), read from BitChute's API, and channels and playlists, listed 25 videos a page from the old site. A video's file is checked on BitChute's file servers in turn, as yt-dlp checks it, and a live stream gives its HLS renditions. A location block is reported as yt-dlp reports it with `--no-geo-bypass`.
- Adapters gain `mmrl.check_formats`, false with `--no-check-formats`. In the C API (ABI 27): `no_check_formats` in `mmrl_config`.
- `mmrl.fetch` takes `warn = false` with `fatal = false`, which gives the error text back with no warning, and `mmrl.http_error` raises or warns the error a refused response would give, for an adapter that reads the body of that response first.
- A playlist entry that is yt-dlp's `url_transparent` keeps its own fields over the video's when it is discovered, as in yt-dlp. In the C API (ABI 27): `mmrl_discover_entry`, which the CLI now uses for every playlist entry.
- With `-J`, a URL that fails prints `null`, as yt-dlp does.
- Checked by replay against yt-dlp 2026.12.12 on 19 cases (`tests/fixtures/sites/bitchute.json`). All 172 site cases match.

Known differences from yt-dlp:

- yt-dlp's detection of BitChute players embedded in other pages is not supported yet.
- A file server that cannot be reached at all, rather than one that refuses the file, is reported with mmrl's own text for the network error.
- A channel or playlist reads its first page before the playlist is listed, so a first page that fails ends the discovery before yt-dlp's playlist messages would show.

#### 9p. SoundCloud adapters (done)

- Adapters for SoundCloud, written after yt-dlp's `soundcloud.py`: tracks (with a secret token for private links), sets and the API's playlist links, and `w.soundcloud.com` player embeds. They read SoundCloud's public API with the client id its web player uses, found in the site's scripts, so no site JavaScript runs. A track gets the original upload when SoundCloud offers it, and its HLS and progressive renditions; `--write-comments` reads its comments page by page. Signing in takes an OAuth token as the password (`-u oauth -p TOKEN`) or the `oauth_token` cookie; a plain password is refused with yt-dlp's message.
- `--extractor-args` reach adapters: `mmrl.configuration_arg` reads them, as SoundCloud's `formats` argument picks which renditions to list. `--extractor-retries` and `--retry-sleep extractor:...` apply to adapters that retry a request the site refused for now, through `mmrl.extractor_retries` and `mmrl.report_retry`. In the C API (ABI 28): `extractor_args`, `extractor_retries` and `retry_sleep_extractor` in `mmrl_config`.
- Adapters also gain `mmrl.ignore_no_formats_error`, `mmrl.urlhandle_detect_ext`, `metadata_available` for `mmrl.geo_restricted`, `{ bare = true }` for `mmrl.fail`, and the media field `protocol_name`.
- With `--verbose`, the CLI prints yt-dlp's "Formats sorted by" line (after the user's and the extractor's sort orders, when given) and "Default format spec". A video with no formats ends with yt-dlp's note asking for a bug report, pointing to mmrl's tracker.
- A playlist no longer gets a `thumbnail` field picked from its thumbnails, as yt-dlp gives one only to videos.
- Checked by replay against yt-dlp 2026.12.12 on 56 cases (`tests/fixtures/sites/soundcloud.json`). All 228 site cases match. The site vectors leave out yt-dlp's `--verbose` header about Python and the machine, which mmrl does not print.

Known differences from yt-dlp:

- SoundCloud's "encrypted-hls" renditions are always skipped, even when `formats` asks for them, and count as DRM when asked for by name, since playing them means undoing SoundCloud's encryption. yt-dlp lists them. Formats marked as DRM (`ctr-` and `cbc-`) are skipped, as in yt-dlp.
- Each SoundCloud adapter finds the client id itself, and yt-dlp's cache of it between runs is not kept. A token is checked by each adapter that signs in, where yt-dlp shares the headers of the first.
- Mixcloud is left out on purpose: its stream URLs are hidden with a key, a protection measure mmrl does not undo.

#### 9q. SoundCloud user pages, stations, related tracks and search (done)

- Adapters for SoundCloud user pages (`soundcloud.com/<user>` and its tracks, albums, sets, reposts, likes, spotlight and comments tabs), user links on the API (`api.soundcloud.com/users/<id>`), track stations, a track's albums, sets and recommended tracks, and search (`scsearch:`, `scsearch10:`, `scsearchall:`). The lists come 200 entries a page, and a page the API answers with 502 is tried again, as `--extractor-retries` says.
- A playlist's entries may include empty ones (`mmrl.null` from an adapter), which keep their place in the numbering, as yt-dlp's `None` entries do. In the C API (ABI 29): the result kind `MMRL_RESULT_EMPTY`.
- An adapter can leave a list's first page to `page`, as yt-dlp reads the pages from a generator: the playlist is announced first, and a page that fails is reported without the `[adapter]` prefix, after which the CLI keeps what it has and ends the list. Messages printed once stay printed across a playlist's pages.
- A search for a count now pages as the host asks, ending once it holds the count, so a page that fails is reported in its turn, as in yt-dlp; before ABI 29, the library gathered the pages itself. A search's `webpage_url` is the search itself, with yt-dlp's `webpage_url_basename`. A search-only adapter may list no hosts.
- Checked by replay against yt-dlp 2026.12.12 on 32 more cases (88 in `tests/fixtures/sites/soundcloud.json`). All 260 site cases match.

Known differences from yt-dlp:

- When a user, station or related list cannot be read because SoundCloud's answer has no `username`, `title` or `id`, mmrl names the playlist with `None` or reports that it could not read the answer, where yt-dlp stops with a Python error.

#### 9r. yt-dlp's cache (done)

- The library keeps yt-dlp's cache: one JSON file per section and key, under a folder the host names with `mmrl_set_cache_dir` (ABI 30). `mmrl_remove_cache` removes the folder, as `--rm-cache-dir` does. Adapters read and write it with `mmrl.cache_load` and `mmrl.cache_store`, with yt-dlp's file names, version check and messages.
- The CLI takes `--cache-dir`, `--no-cache-dir` and `--rm-cache-dir` as yt-dlp does. `--rm-cache-dir` needs no URL.
- SoundCloud keeps its client id in the cache, as yt-dlp does, and looks up a new one when the cached id is refused.
- Checked by replay against yt-dlp 2026.12.12 on 7 more SoundCloud cases that start from a cache and compare it afterwards (95 in `tests/fixtures/sites/soundcloud.json`), and on 5 more command-line cases for `--rm-cache-dir`. All 267 site cases match.

Known differences from yt-dlp:

- The default folder is `~/.cache/mmrl` (under `$XDG_CACHE_HOME` when set), and files are marked `mmrl_version`. A file without a version counts as version 0.
- A folder that does not look like a cache folder is refused with one `Exception:` line and exit status 1, where yt-dlp prints a traceback. A cache file that cannot be written is reported with the system's message for the error.

#### 9s. Vimeo video adapter (done)

- `adapters/vimeo.lua` reads Vimeo videos from player pages, vimeo.com pages and Vimeo's API (the android and web clients, chosen with `--extractor-args "vimeo:client=..."`). It reads progressive, HLS and DASH formats, subtitles, chapters, live events, the original file's download, unlisted links with their hash, rented trailers and showcase pages. It signs in with `--username` and `--password` or `.netrc` (machine `vimeo`), and takes `--video-password` for password-protected videos and showcases. A cached android token is used as yt-dlp uses it.
- DASH formats marked as protected (`ContentProtection`) stay marked as DRM and are never chosen.
- New helpers: `mmrl.time`, `merge_dicts`, `qualities`, `smuggle_url` and `unsmuggle_url`, `b64encode` and `b64decode`, `jwt_decode_hs256`, and the JSON-LD helpers `yield_json_ld`, `json_ld` and `search_json_ld`.
- The library tidies chapters as yt-dlp's `process_video_result` does: a first chapter at 0 when the list starts later, missing starts and ends filled from the chapters around them or the duration, and `<Untitled Chapter N>` for a chapter without a title.
- The CLI drops DRM-protected formats from what it prints, as yt-dlp does without `--allow-unplayable-formats`, and a video left with none fails with "This video is DRM protected". A live video that is not downloaded from its start gets the date and time in its title.
- Checked by replay against yt-dlp 2026.12.12 on 61 Vimeo cases (`tests/fixtures/sites/vimeo.json`). The replay now fixes yt-dlp's clock and runs in UTC. All 328 site cases match.

Known differences from yt-dlp:

- Vimeo embeds found on other pages don't carry the page's address as the referer.
- The message for a request refused by its TLS fingerprint is not coloured. A `--referer` you give is replaced by the one Vimeo needs.
- JSON-LD fields that describe a format are left out.
- mmrl doesn't fetch a new android token itself, as yt-dlp doesn't.
- Vimeo's event pages are read since part 9v.

#### 9t. Vimeo list pages (done)

- Six adapters list Vimeo's pages of videos: channels (`vimeo-channel.lua`), users (`vimeo-user.lua`), groups (`vimeo-group.lua`), likes (`vimeo-likes.lua`), the signed-in Watch Later list (`vimeo-watchlater.lua`), and albums and showcases with their embed pages (`vimeo-album.lua`). Albums are read from Vimeo's API, 100 videos a page, and take `--video-password` for a protected showcase. All of them sign in as the video adapter does.
- With `--flat-playlist`, each printed entry now gets its own page address and the adapter its `ie_key` names, as yt-dlp's `add_default_extra_info` gives them.
- The CLI knows a list's length when the adapter gave it whole, and otherwise only once a read has gone past its last entry, as yt-dlp does. So `-I` on a list read page by page leaves `playlist_count` empty, as in yt-dlp.
- Checked by replay against yt-dlp 2026.12.12 on 43 cases (`tests/fixtures/sites/vimeo-lists.json`). All 371 site cases match.

Known differences from yt-dlp:

- The `:vimeowatchlater` keyword isn't taken; use the Watch Later page's address.
- A `--referer` you give isn't passed on to an album's embedded videos. Only a referer smuggled into the address is.
- Each Vimeo adapter keeps its own sign-in token, where yt-dlp shares one across its Vimeo extractors.

#### 9u. Vimeo on-demand, review, VHX and Pro pages (done)

- An adapter file can now list `variants`: MMRL runs the file again for each one, with the variant's name as the chunk's argument, so one file can make several adapters that share their code. `adapters/vimeo.lua` uses this for four adapters that yt-dlp reads with its Vimeo video code: `vimeo:ondemand` (on-demand pages), `vimeo:review` (review links, with `--video-password` for a locked one and the original file for a signed-in account), `vhx:embed` (VHX player embeds) and `vimeo:pro` (Vimeo Pro pages, with the page's password form, handing the embedded player to the video adapter).
- A KeyError inside a Vimeo adapter is now reported as yt-dlp reports it, under the address's id with no adapter name.
- Checked by replay against yt-dlp 2026.12.12 on 25 new cases in `tests/fixtures/sites/vimeo.json` and one in `vimeo-lists.json`. All 397 site cases match.

Known differences from yt-dlp:

- VHX embeds found on other pages aren't picked up yet, as no adapter looks for embeds on other sites' pages.
- Vimeo's event pages are read since part 9v.

#### 9v. Vimeo live event pages (done)

- `vimeo:event`, a fifth variant of `adapters/vimeo.lua`, reads Vimeo live events (`vimeo.com/event/<id>`, with its embed page, an unlisted hash or a video in the event) from Vimeo's live events API, as yt-dlp's VimeoEventIE does. A video that was live is handed to the Vimeo video adapter with the event as its display id. A stream that is live now is read from its player config. An embed-only event is read from its embed page, and an event that hasn't started gives "This live event is scheduled for ...". `--video-password` opens a password-protected event.
- A url_transparent result's page now also replaces a page address that the result it leads to gives itself, as yt-dlp does.
- Checked by replay against yt-dlp 2026.12.12 on 22 new cases in `tests/fixtures/sites/vimeo.json`. All 419 site cases match.

Known differences from yt-dlp:

- Event embeds found on other pages aren't picked up, and a `--referer` you give isn't passed to the events API. Only a referer smuggled into the address is.

#### 9w. Twitch videos, clips and live streams (done)

- `adapters/twitch.lua` reads Twitch past broadcasts and highlights (`twitch:vod`), clips (`twitch:clips`) and live streams (`twitch:stream`) from Twitch's GraphQL API and its HLS playlists, as yt-dlp's TwitchVodIE, TwitchClipsIE and TwitchStreamIE do. It reads the moments a broadcast marks as chapters (or one chapter for the game played), the `?t=` start time, reruns, subscriber-only and geo-blocked videos, and clips with their old archive ids. It signs in with `--username` and `--password` or `.netrc` (machine `twitch`), with `--twofactor` for a two-factor account, and uses the `auth-token` cookie when you give one. `--extractor-args "twitch:client_id=..."` sets the API client id.
- A broadcast's storyboard (its seek preview images) is offered as `sb0`, `sb1` and so on, and is downloaded as one MHTML file, as yt-dlp's MHTML downloader writes it. Formats can now carry `rows`, `columns`, `aspect_ratio` and the ffmpeg arguments yt-dlp passes in `downloader_options`.
- Formats printed with `-j` now carry their `fragments`. Whole-number preferences and qualities print as integers, a computed aspect ratio rounds as Python's `round` does, and thumbnails and chapters keep the order of an `mmrl.ordered` table.
- Checked by replay against yt-dlp 2026.12.12 on 52 cases (`tests/fixtures/sites/twitch.json`). All 471 site cases match.

Known differences from yt-dlp:

- A storyboard from a DASH manifest isn't read yet.

#### 9x. Twitch list pages and live streams from their start (done)

- The Twitch adapter now reads a channel's videos (`twitch:videos`, with yt-dlp's `filter` and `sort`), its clips (`twitch:videos:clips`, with `range`), its collections (`twitch:videos:collections`) and one collection (`twitch:collection`). Pages are fetched as the playlist is read, as yt-dlp's generators fetch them, so `-I` and `--flat-playlist` ask for no more pages than they need.
- `--live-from-start` now works. A Twitch stream looks for the channel's newest past broadcast first and gives that when it began with the stream, as yt-dlp's TwitchStreamIE does; broadcasts read with it download from their first segment. A live video keeps only the formats marked `is_from_start` with `--live-from-start` and only the others without it, with yt-dlp's error when none are left.
- In the C API (ABI 31): `live_from_start` in `mmrl_config` tells adapters, through `mmrl.live_from_start()`, and `MMRL_SELECT_LIVE_FROM_START` makes `mmrl_select_formats` keep only the formats from the start.
- Checked by replay against yt-dlp 2026.12.12 on 45 more cases (`tests/fixtures/sites/twitch-lists.json`). All 516 site cases match.

Known differences from yt-dlp:

- When a page of a list brings back the cursor of the page before, yt-dlp asks for the same page again without end; mmrl stops there.

#### 9y. Pinterest pins and boards (done)

- `adapters/pinterest.lua` reads Pinterest pins (`pinterest.com/pin/<id>`, on every Pinterest country domain) and boards (`pinterest:collection`, `pinterest.com/<user>/<board>`) from Pinterest's resource API, as yt-dlp's PinterestIE and PinterestCollectionIE do. A pin gives its HLS and MP4 videos (from a video pin or an idea pin's pages), its images as thumbnails, its counts and tags. A pin that embeds a video from another site hands that page on. A board is read page by page with its bookmarks.
- A playlist's videos can now name their own adapter with `ie`, and may come with no formats, as a board's image pins do. Formats can carry their own `duration`, and a format with only a width shows its resolution as `<width>x?`.
- With `-J`, a board's videos now take the board's `webpage_url_basename` and `webpage_url_domain`, and a video with no formats under `--ignore-no-formats-error` keeps its file name in `requested_downloads`, as yt-dlp does.
- Creating an instance is about three times faster: the shared Lua helpers and each adapter file are compiled once per process and loaded as bytecode into each adapter's Lua state.
- Checked by replay against yt-dlp 2026.12.12 on 46 cases (`tests/fixtures/sites/pinterest.json`). All 562 site cases match.

Known differences from yt-dlp:

- When a board page brings back the bookmark it was asked with, yt-dlp asks for the same page again without end; mmrl stops there.

#### 9z. Bluesky posts (done)

- `adapters/bluesky.lua` reads Bluesky posts (`bsky.app/profile/<handle>/post/<id>`, and `main.bsky.dev`) from Bluesky's public API, as yt-dlp's BlueskyIE does. A post's video comes as its HLS playlist and as the original file from the author's data server, found from their DID document, with its captions. A link the post shares to another site is followed to that site, a post that quotes another gives the quoted post's video, and a post with both a link and a video is a playlist of the two.
- `--print` can now show `formats_table`, `thumbnails_table`, `subtitles_table` and `automatic_captions_table`, the tables `-F`, `--list-thumbnails` and `--list-subs` print. A video's sorted formats are in its fields from the `pre_process` stage on, as in yt-dlp.
- A page that generic discovery can't download gives yt-dlp's error, "[generic] <name>: Unable to download webpage: HTTP Error 404: Not Found".
- Checked by replay against yt-dlp 2026.12.12 on 47 cases (`tests/fixtures/sites/bluesky.json`). All 609 site cases match.

Known differences from yt-dlp:

- `at://` addresses aren't accepted yet; mmrl takes only http and https addresses.

#### 9z2. Tumblr posts (done)

- `adapters/tumblr.lua` reads Tumblr posts (`<blog>.tumblr.com/post/<id>` and `www.tumblr.com/<blog>/<id>`) as yt-dlp's TumblrIE does. It reads the post's page, and with the API token from Tumblr's sign-in page, the post itself from Tumblr's API, which dashboard-only posts need. A video Tumblr hosts comes in two qualities when its player page has them. A video the post embeds from another site becomes that site's page, and a post with several videos is a playlist.
- Signing in (`--username`, `--password`, `--netrc` machine `tumblr`) asks for a two-factor code when Tumblr wants one, or takes it from `--twofactor`. Adapters can read that option with the new `mmrl.twofactor_given()`.
- `mmrl.parse_json` is yt-dlp's `_parse_json`. JSON that does not parse gives Python's own message, such as "Expecting value in '<html>': line 1 column 1 (char 0)". It is checked against 281 helper cases made with yt-dlp.
- A flat playlist entry that names its adapter now prints with the id that adapter reads from its URL, as yt-dlp's `--flat-playlist --print id` does. The C API gives it as `mmrl_result_temp_id` (ABI 32).
- Checked by replay against yt-dlp 2026.12.12 on 51 cases (`tests/fixtures/sites/tumblr.json`). All 660 site cases match.

Known differences from yt-dlp:

- yt-dlp crashes on a post whose player page gives two qualities when it has no API token (Python's UnboundLocalError), and on a text block with no text (a TypeError). mmrl goes on: the thumbnail comes from the page, and a text block with no text is left out of the description.
- Embeds from YouTube and TikTok point to adapters mmrl doesn't have yet, so those entries are found but can't be discovered.

#### 9z3. Instagram posts (done)

- `adapters/instagram.lua` reads Instagram posts, reels and IGTV videos (`instagram.com/p/<shortcode>`, `/reel/`, `/reels/`, `/tv/`, with or without a user name in front) as yt-dlp's InstagramIE does without browser impersonation. Signed out, it sets up a session on Instagram's front page, asks Instagram's API whether the post can be seen, and reads the post from the data its page carries: its video files, its DASH formats, thumbnails and comments. A post with several videos is a playlist, "Post by <user>".
- With account cookies (`--cookies` with a `sessionid` cookie), it reads the post from Instagram's API instead. When the cookies no longer work, it says so, drops the session cookie and goes back to the signed-out way, as yt-dlp does. `--extractor-args instagram:app_id=ios` uses the iOS app's id and API host.
- The errors are yt-dlp's: a post Instagram's API refuses, an age-restricted video, a private post, the sign-in page in place of the post (too many signed-out requests), an empty answer, and a post with no video.
- Shortcodes and media ids convert with whole-number arithmetic of any size, as Python's do, since Instagram's ids can pass 2^63.
- New adapter helpers: `mmrl.clear_cookie` (yt-dlp's `cookiejar.clear`) and `mmrl.bug_reports_message`. `mmrl.mpd_formats` takes `""` as its URL for a manifest that came inside an API answer, as yt-dlp's `_parse_mpd_formats` does with no `mpd_url`. A playlist can carry `http_headers`, shown in `-J`.
- The site replay harness can now give a case a cookies file (`cookies`, passed as `--cookies`).
- Checked by replay against yt-dlp 2026.12.12 on 49 cases (`tests/fixtures/sites/instagram.json`). All 709 site cases match.

Known differences from yt-dlp:

- yt-dlp also asks Instagram's GraphQL API for a signed-out post, but only when it can impersonate a browser (with curl_cffi installed). mmrl does not impersonate, so it always takes the page route that yt-dlp takes without curl_cffi.
- Instagram's user, tag and story pages, which yt-dlp reads through Instagram's GraphQL API, still to come.

#### 9z4. Instagram app links (done)

- `instagram://media?id=<media id>` links from Instagram's app, as yt-dlp's InstagramIOSIE takes them: the "InstagramIOS" variant of `adapters/instagram.lua` turns the media id into the post's shortcode and hands `http://instagram.com/tv/<shortcode>` to the Instagram adapter.
- Adapters can now take app links: a new `schemes` field lists the URL schemes an adapter claims besides http(s). `mmrl_initialize`, `mmrl_discover` and the CLI take such a link only when an adapter claims its scheme; any other URL that is not http(s), file: or data: is refused as before.
- When a page's adapter hands over another page, the library now says "[adapter] Extracting URL: <page>" for that page, as yt-dlp does.
- Checked by replay against yt-dlp 2026.12.12 on 5 cases (`tests/fixtures/sites/instagramios.json`). All 714 site cases match.

Known differences from yt-dlp:

- An `instagram://` link that is not a media link is refused as an unsupported URL. yt-dlp hands it to its generic extractor, which fails to download it.

#### 9z5. X (Twitter) posts (done)

- Posts on twitter.com, x.com, mobile.twitter.com and X's onion address, as yt-dlp's TwitterIE reads them (`adapters/twitter.lua`): from X's GraphQL API with a guest token, or as the signed-in account when the cookies carry `auth_token`. `--extractor-args twitter:api=legacy` uses X's older API and `api=syndication` the embed service, and a rate-limited API falls back to the embed service, as in yt-dlp.
- A post's videos and those of the post it quotes, retweets, posts behind a visibility notice, and video cards (player, summary, unified, amplify and promo cards, read from their VMAP files). A post with more than one video is a playlist, and `/video/<n>` picks one unless `--yes-playlist` is given. A post with no video hands its first link on, as yt-dlp does.
- X's own messages come through as yt-dlp words them: removed and protected posts, posts that need an adult account, API errors, and a missing guest token.
- The "twitter:shortener" variant follows t.co links (`https://t.co/<code>` and `tco:<code>`), skipping X's unsafe-link warning page.
- Fixes found on the way: format sorting now uses yt-dlp's current protocol order (`mms` and `rtsp` are no longer ranked), `uploader_url` and `channel_url` may be empty as yt-dlp's `format_field` leaves them, and a scheme an adapter claims, such as `tco:`, is no longer read as a search prefix.
- Checked by replay against yt-dlp 2026.12.12 on 60 cases (`tests/fixtures/sites/twitter.json`). All 774 site cases match.

Known differences from yt-dlp:

- VMAP files are read with patterns, not a full XML parser.
- Broadcast and Spaces cards handed their links on to adapters mmrl did not have yet; 9z6 adds them.
- TikTok waits: yt-dlp's TikTok code solves a bot challenge and sends headers meant to get past the site's blocking, which mmrl does not do.

#### 9z6. The rest of X (done)

- Five more variants in `adapters/twitter.lua`, following yt-dlp's twitter.py:
  - "twitter:card": `i/cards/tfw/v1/<id>` and `i/videos/<id>` links lead to the post.
  - "twitter:amplify": Amplify pages on amp.twimg.com, read from their VMAP files, with the page's thumbnail and player size.
  - "twitter:broadcast": live broadcasts (`i/broadcasts/<id>`), live or replayed, with the title, host, view counts and thumbnails. A broadcast that has not started says when it starts, in the local time zone, as yt-dlp does. A geoblocked one stops with yt-dlp's message; mmrl does not get around the block.
  - "twitter:event": an event's timeline is a playlist of its posts, or leads to its one broadcast, keeping the event's id as `display_id`.
  - "twitter:spaces": Spaces, live, replayed, upcoming or ended, with their speakers in the description. Audio Spaces are marked as yt-dlp's `m3u8` protocol, so ffmpeg downloads them, as yt-dlp does.
- New for adapters: `mmrl.local_strftime` writes a time in the local zone, and a format's `protocol_name` may be `"m3u8"` for an HLS stream yt-dlp gives to ffmpeg. A `"url"` result's `ie` may name an adapter by its key as well as its name, so a flat entry's id is read from that adapter's URL pattern, as yt-dlp's `get_temp_id` does.
- Checked by replay against yt-dlp 2026.12.12 on 48 more cases (108 for X). All 822 site cases match.

Known differences from yt-dlp:

- An Amplify page with no formats stops with "No video formats found", where yt-dlp stops on an internal IndexError.

#### 9z7. Wistia (done)

- `adapters/wistia.lua`, following yt-dlp's wistia.py, with two variants:
  - "Wistia": a media's embed JSON, from `wistia:<id>` links and `iframe` and `medias` pages on wistia.com and wistia.net. Every rendition is a format, the original file ranked first, with yt-dlp's `.ts` copy of each HLS stream. A link ending in `.bin` gets its real extension from a HEAD request, as yt-dlp does, for formats and thumbnails. Captions become subtitles. A password-protected video takes `--video-password`.
  - "WistiaPlaylist": a playlist's embedded medias, each one read in full.
  - "WistiaChannel": a channel's videos and episodes as `wistia:<id>` entries. A channel link that names one of its videos (`wmediaid` or `wvideo`) gives that video with `--no-playlist`, as yt-dlp does. When the channel's JSON is refused, its page's data is read instead.
- New for adapters: a `"url"` result may point to an app link that an adapter takes, such as `wistia:<id>`. Its `webpage_url_basename` and `webpage_url_domain` follow yt-dlp's `url_basename` and `get_domain`.
- Checked by replay against yt-dlp 2026.12.12 on 36 cases. All 858 site cases match.
- yt-dlp also finds Wistia players embedded in other pages. That waits for generic discovery to reach yt-dlp's.

#### 9z8. Dropbox (done)

- `adapters/dropbox.lua`, following yt-dlp's dropbox.py: shared files (`/s/`, `/scl/fi/`, `/e/scl/fi/`) and files in shared folders (`/sh/`, `/scl/fo/`). The page's base64 data blobs are read last first, as yt-dlp reads them, for the HLS stream, its subtitles and its thumbnail. When the file may be downloaded, the original becomes the `original` format (`?dl=1`), ranked first. The title is the file name without its extension.
- A password-protected file takes `--video-password`: the password goes to Dropbox's form with the `t` cookie the page set, and the page is read again.
- Checked by replay against yt-dlp 2026.12.12 on 30 cases. All 888 site cases match.

#### 9z9. Coub (done)

- `adapters/coub.lua`, following yt-dlp's coub.py: coubs from `coub.com/view/`, `/embed/` and `/coubs/` links, `coub:<id>` links and the old Flash player's links, read from Coub's v2 API. The HTML5 video and audio streams are formats ranked by quality, with the iPhone file and the mobile audio after them. The age limit is 18 or 0 when Coub says, and unknown when it doesn't.
- Format selection: a merged pick whose one video stream has no size now shows `resolution` "unknown", as yt-dlp's `format_resolution` gives it.
- Checked by replay against yt-dlp 2026.12.12 on 23 cases. All 911 site cases match.

#### 9za. Medal (done)

- `adapters/medaltv.lua`, following yt-dlp's medaltv.py: game clips from `medal.tv/games/<game>/clips/<id>` links, read from Medal's content API. The HLS stream and the source file are formats, the source ranked first; links to Medal's guest placeholder are left out. With no formats left, the clip's social video link is used instead, with yt-dlp's warning.
- Checked by replay against yt-dlp 2026.12.12 on 16 cases. All 927 site cases match.

#### 9zb. 9GAG (done)

- `adapters/ninegag.lua`, following yt-dlp's ninegag.py: animated posts from `9gag.com/gag/<id>` links, read from 9GAG's post API. Each video file is a format, with its VP8, VP9 and H.265 copies; the pictures are thumbnails, WebP copies included. A post that isn't animated ends with yt-dlp's "does not contain a video" error, or its warning with `--ignore-no-formats-error`. 9GAG's API is one yt-dlp asks to reach with browser impersonation; mmrl shows yt-dlp's warning for it and sends the request as usual.
- Checked by replay against yt-dlp 2026.12.12 on 13 cases. All 940 site cases match.

#### 9zc. Telegram (done)

- `adapters/telegram.lua`, following yt-dlp's telegram.py: videos in a public channel's post (`t.me/<channel>/<id>`), read from the post's embed frame. A post with more than one video is a playlist, unless `--no-playlist` or a `single` query asks for the one video; then the video with the post's own id is given.
- An adapter can now end as a yt-dlp extractor that returns None does, with `mmrl.returned_nothing()`. The C API gives `MMRL_ERR_NOTHING` (ABI 33), and the command line prints yt-dlp's "Extractor telegram:embed returned nothing" warning and goes on with no error.
- Checked by replay against yt-dlp 2026.12.12 on 16 cases. All 956 site cases match.

#### 9zd. Flickr (done)

- `adapters/flickr.lua`, following yt-dlp's flickr.py: videos from `flickr.com/photos/<user>/<id>` links, read from Flickr's REST API with the key the site hands its own pages. Each stream is a format, ranked as yt-dlp ranks them, and the video's uploader, counts, tags and license come with it. A photo ends with yt-dlp's "not a video" error, and an API error with Flickr's own message.
- A tag with no text, which yt-dlp keeps as None, is left out, since mmrl's tags hold text only.
- Checked by replay against yt-dlp 2026.12.12 on 16 cases. All 972 site cases match.

#### 9ze. Clyp (done)

- `adapters/clyp.lua`, following yt-dlp's clyp.py: audio clips from `clyp.it/<id>` links, read from Clyp's API, with the Ogg and MP3 copies (secure ones included) and the WAV stream the clip's page names as formats. A private clip's `token` goes to the API.
- Checked by replay against yt-dlp 2026.12.12 on 13 cases. All 985 site cases match.

#### 9zf. Vocaroo (done)

- `adapters/vocaroo.lua`, following yt-dlp's vocaroo.py: recordings from `vocaroo.com/<id>`, `vocaroo.com/embed/<id>` and `voca.ro/<id>` links. The MP3's address follows from the id, and a HEAD request checks it and gives the upload time.
- An adapter can now give a video that is its own one format, with `single_format = true`, as a yt-dlp extractor that returns `url` on the video. The command line then prints it as yt-dlp does, with no `formats` list.
- Checked by replay against yt-dlp 2026.12.12 on 11 cases. All 996 site cases match.

#### 9zg. Audiomack (done)

- `adapters/audiomack.lua` and `adapters/audiomack-album.lua`, following yt-dlp's audiomack.py: songs from `audiomack.com/song/...` and `audiomack.com/<artist>/song/...` links, and albums from the same kinds of `album` links, read from Audiomack's API one song at a time. A song that only wraps a SoundCloud track goes to the SoundCloud adapter.
- In the C API (ABI 34): `clock` in `mmrl_config` sets the time `mmrl.time()` gives adapters. The command line passes its own clock, so the replay tests can fix the time that Audiomack's API addresses carry.
- Playlist entries that are their own one format now print as yt-dlp prints them with `-J`, with no `formats` list.
- Two limits remain: mmrl gives an album with no songs an id from its address where yt-dlp gives none, and refuses a song with an empty id where yt-dlp reports that one song and goes on. Both only happen when the API answers oddly.
- Checked by replay against yt-dlp 2026.12.12 on 20 cases. All 1016 site cases match.

#### 9zh. Freesound (done)

- `adapters/freesound.lua`, following yt-dlp's freesound.py: sounds from `freesound.org/people/<user>/sounds/<id>` links, read from the sound's page, with the uploader, description, length, upload date and tags. When the page names the low-quality preview, the high-quality MP3 is offered beside it.
- Checked by replay against yt-dlp 2026.12.12 on 11 cases. All 1027 site cases match.

#### 9zi. ReverbNation (done)

- `adapters/reverbnation.lua`, following yt-dlp's reverbnation.py: songs from `reverbnation.com/<artist>/song/<id>` links, read from ReverbNation's API, with the artist and both pictures the API names.
- Checked by replay against yt-dlp 2026.12.12 on 11 cases. All 1038 site cases match.

#### 9zj. The Hype Machine (done)

- `adapters/hypem.lua`, following yt-dlp's hypem.py: tracks from `hypem.com/track/<id>` links, read from the track list in the page and the site's source API, with the artist, length and posting time.
- Checked by replay against yt-dlp 2026.12.12 on 13 cases. All 1051 site cases match.

#### 9zk. Megaphone (done)

- `adapters/megaphone.lua`, following yt-dlp's megaphone.py: podcast episodes from `player.megaphone.fm/<id>` players, read from the player's page, with the show as the creator, the picture and the length. A player embedded in another page is found by generic discovery's iframe search rather than yt-dlp's embed pattern.
- Checked by replay against yt-dlp 2026.12.12 on 14 cases. All 1065 site cases match.

#### 9zl. Audioboom (done)

- `adapters/audioboom.lua`, following yt-dlp's audioboom.py: podcast episodes from `audioboom.com/posts/<id>` (and the older `/boos/` links), read from the episode page's player data, with the page's meta tags filling in what the player data leaves out.
- `mmrl.search_json` now words a JSON parse failure as yt-dlp does, with the JSON reader's own message as the cause, in both its warning and its error.
- Checked by replay against yt-dlp 2026.12.12 on 12 cases. All 1077 site cases match.

#### 9zm. Podbay (done)

- `adapters/podbayfm.lua` and `adapters/podbayfm-channel.lua`, following yt-dlp's podbayfm.py: podcast episodes from `podbay.fm/p/<show>/e/<number>`, read from the page's Next.js data, and whole shows from `podbay.fm/p/<show>`, ten episodes to a page from Podbay's API. A show's episodes are Podbay episodes, with each episode's own page as its address.
- Checked by replay against yt-dlp 2026.12.12 on 16 cases. All 1093 site cases match.

#### 9zn. Libsyn (done)

- `adapters/libsyn.lua`, following yt-dlp's libsyn.py: podcast episodes from Libsyn's player at `html5-player.libsyn.com/embed/episode/id/<id>`, with the show and episode titles, description, picture, release date, length and each of the player's audio links as a format. A player embedded in another page is found by generic discovery's iframe search rather than yt-dlp's embed pattern.
- Checked by replay against yt-dlp 2026.12.12 on 12 cases. All 1105 site cases match.

#### 9zo. Spreaker (done)

- `adapters/spreaker.lua` and `adapters/spreaker-show.lua`, following yt-dlp's spreaker.py: episodes from `api.spreaker.com/episode/<id>`, its download and v2 links, and `spreaker.com/episode/<slug>-<id>`, read from Spreaker's API with any `key=` the link carries; and whole shows from `api.spreaker.com/show/<id>`, `spreaker.com/podcast/<slug>--<id>` and `spreaker.com/show/<id>/episodes/feed`, a hundred episodes to a page, read only as the list is read.
- A video in a playlist may now set its own `extractor_key`, as yt-dlp's show episodes do.
- Checked by replay against yt-dlp 2026.12.12 on 22 cases. All 1127 site cases match.

#### 9zp. Acast (done)

- `adapters/acast.lua` and `adapters/acast-channel.lua`, following yt-dlp's acast.py: episodes from `shows.acast.com/<show>/episodes/<episode>`, `www.acast.com/<show>/<episode>`, `embed.acast.com` and `play.acast.com/s/<show>/<episode>`, and whole shows from `www.acast.com/<show>` and the other show links, both read from Acast's feeder API, with the tracking prefixes taken off the audio's address as yt-dlp's `clean_podcast_url` does.
- A video with a `season_number`, `episode_number` or `chapter_number` and no name for it now gets "Season 4" and the like, as yt-dlp names them.
- Checked by replay against yt-dlp 2026.12.12 on 20 cases. All 1147 site cases match.

#### 9zq. Simplecast (done)

- `adapters/simplecast.lua`, `adapters/simplecast-episode.lua` and `adapters/simplecast-podcast.lua`, following yt-dlp's simplecast.py: episodes from `api.simplecast.com/episodes/<uuid>` and `player.simplecast.com/<uuid>`, episode pages at `<show>.simplecast.com/episodes/<slug>` found through Simplecast's search, and whole shows from `<show>.simplecast.com`, whose episodes are read only as the list is read.
- An adapter now gets the URL as it was given when only the slash after the host is missing, and `webpage_url` and `original_url` keep it, as yt-dlp keeps `https://x.simplecast.com` with no slash added.
- A video may set `webpage_url = mmrl.null`, as yt-dlp keeps an extractor's `None`.
- Checked by replay against yt-dlp 2026.12.12 on 22 cases. All 1169 site cases match.

#### 9zr. iHeartRadio (done)

- `adapters/iheart.lua` and `adapters/iheart-podcast.lua`, following yt-dlp's iheart.py: episodes from `iheart.com/podcast/<show>/episode/<slug>-<id>` and `iheartradio:<id>` links, and whole podcasts from `iheart.com/podcast/<slug>-<id>` and `iheartpodcastnetwork.com`, each episode listed by its `iheartradio:` link with the date, length and picture the list gives.
- The command line now shortens a long link in "Extracting URL" as yt-dlp does, unless `--verbose` is on.
- Checked by replay against yt-dlp 2026.12.12 on 18 cases. All 1187 site cases match.

#### 9zs. Audiodraft (done)

- `adapters/audiodraft-custom.lua` and `adapters/audiodraft-generic.lua`, following yt-dlp's audiodraft.py: contest entries at `<contest>.audiodraft.com/entry/<id>`, through the player entry the page plays, and `www.audiodraft.com/contests/<contest>#entries&eid=<id>` links, both read from Audiodraft's player API.
- Checked by replay against yt-dlp 2026.12.12 on 11 cases. All 1198 site cases match.

#### 9zt. Livestreamfails (done)

- `adapters/livestreamfails.lua`, following yt-dlp's livestreamfails.py: clips at `livestreamfails.com/clip/<id>` and `/post/<id>`, from the site's clip API.
- Checked by replay against yt-dlp 2026.12.12 on 9 cases.

#### 9zu. SEN (done)

- `adapters/sen.lua`, following yt-dlp's sen.py: videos at `sen.com/video/<id>`, with the HLS stream the API's player names (or SEN's default manifest) and the title, description and tags from its details.
- Checked by replay against yt-dlp 2026.12.12 on 8 cases.

#### 9zv. Graspop (done)

- `adapters/graspop.lua`, following yt-dlp's graspop.py: festival videos at `vod.graspop.be/<lang>/<id>/`, from Proximus's video centre, with the manifest asked for over plain HTTP as yt-dlp does.
- Checked by replay against yt-dlp 2026.12.12 on 7 cases. All 1222 site cases match.

#### 9zw. Cozy.tv (done)

- `adapters/cozytv.lua`, following yt-dlp's cozytv.py: replays at `cozy.tv/<user>/replays/<date>`, with the details from Cozy's API and the replay's HLS stream and subtitles.
- Checked by replay against yt-dlp 2026.12.12 on 7 cases.

#### 9zx. KommuneTV (done)

- `adapters/kommunetv.lua`, following yt-dlp's kommunetv.py: council meetings at `<town>.kommunetv.no/archive/<id>`, with the HLS stream KommuneTV's API names, its query and fragment taken off.
- Checked by replay against yt-dlp 2026.12.12 on 9 cases.

#### 9zy. Bigo Live (done)

- `adapters/bigo.lua`, following yt-dlp's bigo.py: live rooms at `bigo.tv/<user>`, from Bigo's studio API, with the stream handed to ffmpeg as yt-dlp does, Bigo's own error codes, and the not-live error.
- Checked by replay against yt-dlp 2026.12.12 on 10 cases. All 1248 site cases match.

#### 9zz. Roya TV (done)

- `adapters/roya.lua`, following yt-dlp's roya.py: live channels at `roya.tv/live-stream/<id>`, with the stream from Roya's ticket API and the channel's name from its schedule, which may fail without stopping.
- Checked by replay against yt-dlp 2026.12.12 on 9 cases.

#### 9zza. Masters (done)

- `adapters/masters.lua`, following yt-dlp's masters.py: tournament videos at `masters.com/en_US/watch/<date>/<id>`, with the HLS stream, subtitles and named pictures from the site's content API.
- Checked by replay against yt-dlp 2026.12.12 on 7 cases. All 1264 site cases match.

#### 9zzb. Player FM (done)

- `adapters/playerfm.lua`, following yt-dlp's playerfm.py: episodes at `player.fm/series/<show>/<episode>`, from the JSON Player FM serves at the page's address, with podcast trackers taken off the audio's address.
- Checked by replay against yt-dlp 2026.12.12 on 6 cases.

#### 9zzc. HitRecord (done)

- `adapters/hitrecord.lua`, following yt-dlp's hitrecord.py: records at `hitrecord.org/records/<id>`, from HitRecord's API.
- Checked by replay against yt-dlp 2026.12.12 on 8 cases. All 1278 site cases match.

#### 9zzd. Bild (done)

- `adapters/bild.lua`, following yt-dlp's bild.py: videos at `bild.de/.../<name>-<id>.bild.html`, with the MP4 and HLS sources from the JSON Bild serves beside the page and a warning for any other kind.
- Checked by replay against yt-dlp 2026.12.12 on 8 cases. All 1286 site cases match.

#### 9zze. Tweakers (done)

- `adapters/tweakers.lua`, following yt-dlp's tweakers.py: videos at `tweakers.net/video/<id>`, with the progressive MP4 sources from Tweakers's player playlist. A format's extension may now hold a hyphen inside, as `mimetype2ext` gives `x-unknown` for a type it does not know.
- Checked by replay against yt-dlp 2026.12.12 on 7 cases.

#### 9zzf. ParlView (done)

- `adapters/parlview.lua`, following yt-dlp's parlview.py: the Australian Parliament's recordings at `aph.gov.au/News_and_Events/Watch_Read_Listen/ParlView/video/<id>`, with the HLS stream and details from its video API.
- Checked by replay against yt-dlp 2026.12.12 on 8 cases.

#### 9zzg. GoodGame (done)

- `adapters/goodgame.lua`, following yt-dlp's goodgame.py: live channels at `goodgame.ru/<channel>`, with the stream and channel details from GoodGame's API, and yt-dlp's offline error, which `--ignore-no-formats-error` turns into a warning.
- Checked by replay against yt-dlp 2026.12.12 on 9 cases. All 1310 site cases match.

#### 9zzh. Maariv (done)

- `adapters/maariv.lua`, following yt-dlp's maariv.py: videos in Maariv's player, `player.maariv.co.il/public/player.html?media=<id>`, with the HLS stream and MP4 files from Walla's media API.
- Checked by replay against yt-dlp 2026.12.12 on 7 cases.

#### 9zzi. ettu.tv (done)

- `adapters/ettutv.lua`, following yt-dlp's ettutv.py: table tennis videos at `ettu.tv/.../playerpage/<id>`, with the stream that the player settings' stream access gives.
- Checked by replay against yt-dlp 2026.12.12 on 7 cases.

#### 9zzj. Monster Siren (done)

- `adapters/monstersiren.lua`, following yt-dlp's hypergryph.py: songs at `monster-siren.hypergryph.com/music/<id>`, with the lyrics as English subtitles and the album's name, notes and cover, which may fail without stopping.
- Checked by replay against yt-dlp 2026.12.12 on 8 cases. All 1332 site cases match.

#### 9zzk. Culture Unplugged (done)

- `adapters/cultureunplugged.lua`, following yt-dlp's cultureunplugged.py: documentaries at `cultureunplugged.com/documentary/watch-online/play/<id>/<name>`, from the JSON the site keeps for each film.
- Checked by replay against yt-dlp 2026.12.12 on 7 cases.

#### 9zzl. GodResource (done)

- `adapters/godresource.lua`, following yt-dlp's godresource.py: videos and streams at `new.godresource.com/video/<id>`, as HLS or MP4 from GodResource's API.
- Checked by replay against yt-dlp 2026.12.12 on 9 cases.

#### 9zzm. DLive (done)

- `adapters/dlive-vod.lua` and `adapters/dlive-stream.lua`, following yt-dlp's dlive.py: past broadcasts at `dlive.tv/p/<user>+<id>` and live channels at `dlive.tv/<name>`, from DLive's GraphQL API, with the query written as yt-dlp writes it.
- Checked by replay against yt-dlp 2026.12.12 on 9 cases. All 1357 site cases match.

#### 9zzn. StreetVoice (done)

- `adapters/streetvoice.lua`, following yt-dlp's streetvoice.py: songs at `streetvoice.com/<user>/songs/<id>`, with the HLS, MP3 and original files StreetVoice's API gives for each.
- Checked by replay against yt-dlp 2026.12.12 on 7 cases.

#### 9zzo. Rinse FM (done)

- `adapters/rinsefm.lua` and `adapters/rinsefm-show.lua`, following yt-dlp's rinsefm.py: episodes at `rinse.fm/episodes/<slug>` and shows at `rinse.fm/shows/<slug>`, listing the show's episodes that have an audio file.
- A video may now set `webpage_url = ""`, which stays empty with no page fields, as yt-dlp keeps it.
- Checked by replay against yt-dlp 2026.12.12 on 11 cases. All 1375 site cases match.

#### 9zzp. Melon (done)

- `adapters/melonvod.lua`, following yt-dlp's melonvod.py: music videos at `vod.melon.com/video/detail2.htm?mvId=<id>`, from Melon's player and streaming JSON and its HLS playlist.
- Checked by replay against yt-dlp 2026.12.12 on 10 cases. All 1385 site cases match.

#### 9zzq. BerufeTV (done)

- `adapters/berufetv.lua`, following yt-dlp's berufetv.py: films at `web.arbeitsagentur.de/berufetv/.../film;filmId=<id>`, with their HLS and MP4 files and subtitles from the video CDN and the agency's own titles and descriptions where its API has them.
- `webpage_url_basename` now leaves out a `;params` part at the end of an http(s) path, as Python's `urlparse` does, so this page's is `film`.
- Checked by replay against yt-dlp 2026.12.12 on 10 cases. All 1395 site cases match.

#### 9zzr. Premiership Rugby (done)

- `adapters/premiershiprugby.lua`, following yt-dlp's premiershiprugby.py: videos at `www.premiershiprugby.com/watch/<slug>`, from InCrowd Sports' article API and the video's HLS playlist.
- Checked by replay against yt-dlp 2026.12.12 on 9 cases. All 1404 site cases match.

#### 9zzs. LNK (done)

- `adapters/lnk.lua`, following yt-dlp's lnk.py: videos at `lnk.lt/<show>/<id>`, with the HLS streams from LNK's player config. A second stream that the config marks as DRM-protected is left alone, as yt-dlp leaves it.
- Checked by replay against yt-dlp 2026.12.12 on 9 cases. All 1413 site cases match.

#### 9zzt. Arnes Video (done)

- `adapters/arnes.lua`, following yt-dlp's arnes.py: videos at `video.arnes.si/watch/<id>`, with the files and details from Arnes' public video API and the start time from the link's `t=`.
- Checked by replay against yt-dlp 2026.12.12 on 8 cases. All 1421 site cases match.

#### 9zzu. Veo (done)

- `adapters/veo.lua`, following yt-dlp's veo.py: matches at `app.veo.co/matches/<id>`, with the video files from Veo's app API. A panoramic file is listed only once a request for it succeeds, as yt-dlp checks it.
- Checked by replay against yt-dlp 2026.12.12 on 6 cases. All 1427 site cases match.

#### 9zzv. Mocha (done)

- `adapters/mocha.lua`, following yt-dlp's mocha.py: videos at `video.mocha.com.vn/<slug>`, with the MP4 files and HLS streams from Mocha's video API. A channel id the API gives as a number is written as text, since mmrl keeps channel ids as text.
- Checked by replay against yt-dlp 2026.12.12 on 9 cases. All 1436 site cases match.

#### 9zzw. Zhihu (done)

- `adapters/zhihu.lua`, following yt-dlp's zhihu.py: videos at `www.zhihu.com/zvideo/<id>`, with the files and details from Zhihu's API.
- Checked by replay against yt-dlp 2026.12.12 on 6 cases. All 1442 site cases match.

#### 9zzx. Truth Social (done)

- `adapters/truth.lua`, following yt-dlp's truth.py: a post's first attachment and its details from Truth Social's status API. yt-dlp asks to impersonate a browser here; mmrl gives the same warning and sends the request as usual.
- Checked by replay against yt-dlp 2026.12.12 on 8 cases. All 1450 site cases match.

#### 9zzy. Digiteka (done)

- `adapters/digiteka.lua`, following yt-dlp's digiteka.py: Ultimedia and Digiteka player links, with the HLS stream and MP4 files from the player configuration.
- Checked by replay against yt-dlp 2026.12.12 on 8 cases. All 1458 site cases match.

#### 9zzz. TTingLive (done)

- `adapters/flextv.lua`, following yt-dlp's flextv.py: TTingLive live channels (once FlexTV), with the IVS, HLS and FLV streams from the channel API. A 400 from the API means the channel is not live.
- Checked by replay against yt-dlp 2026.12.12 on 8 cases. All 1466 site cases match.

#### 9zzza. De Telegraaf (done)

- `adapters/telegraaf.lua`, following yt-dlp's telegraaf.py: the article's video id from the app's GraphQL API, then the HLS, DASH and progressive files from TMG's playlist.
- Checked by replay against yt-dlp 2026.12.12 on 11 cases. All 1477 site cases match.

#### 9zzzb. Israel National News (done)

- `adapters/israelnationalnews.lua`, following yt-dlp's israelnationalnews.py: an article's embedded YouTube videos, from the site's item API, as a playlist for the YouTube adapter.
- Checked by replay against yt-dlp 2026.12.12 on 6 cases. All 1483 site cases match.

#### 9zzzc. 2M (done)

- `adapters/deuxm.lua` and `adapters/deuxm-news.lua`, following yt-dlp's deuxm.py: 2M replays from the watch API, and news articles' videos from the articles API.
- Checked by replay against yt-dlp 2026.12.12 on 15 cases. All 1498 site cases match.

#### 9zzzd. TV2 Play (done)

- `adapters/tv2hu.lua` and `adapters/tv2hu-series.lua`, following yt-dlp's tv2hu.py: videos with their HLS stream from TV2 Play's search and streaming APIs, show pages as playlists of their ribbons, and ribbons as playlists of their videos.
- Checked by replay against yt-dlp 2026.12.12 on 19 cases. All 1517 site cases match.

#### 9zzze. Dumpert (done)

- `adapters/dumpert.lua`, following yt-dlp's dumpert.py: items, mediabase and embed links, with the video's files, HLS streams and stills from Dumpert's mobile API.
- Checked by replay against yt-dlp 2026.12.12 on 11 cases. All 1528 site cases match.

#### 9zzzf. CrowdBunker (done)

- `adapters/crowdbunker.lua` and `adapters/crowdbunker-channel.lua`, following yt-dlp's crowdbunker.py: videos with their DASH and HLS streams and captions from the divulg.org API, and channels as playlists read page by page.
- Checked by replay against yt-dlp 2026.12.12 on 11 cases. All 1539 site cases match.

#### 9zzzg. Gronkh.tv (done)

- `adapters/gronkh.lua`, `adapters/gronkh-feed.lua` and `adapters/gronkh-vods.lua`, following yt-dlp's gronkh.py: streams with their HLS playlist, subtitles and chapters, the feed of recent and most-viewed streams, and the stream archive read 25 to a page.
- Checked by replay against yt-dlp 2026.12.12 on 16 cases. All 1555 site cases match.

#### 9zzzh. hearthis.at (done)

- `adapters/hearthisat.lua`, following yt-dlp's hearthisat.py: a track's stream and, when its file is a known media type, its download, from hearthis.at's API.
- Checked by replay against yt-dlp 2026.12.12 on 9 cases. All 1564 site cases match.

#### 9zzzi. egghead.io (done)

- `adapters/egghead-lesson.lua` and `adapters/egghead-course.lua`, following yt-dlp's egghead.py: a lesson's HLS, DASH and plain media, and a course's lessons as a playlist.
- Checked by replay against yt-dlp 2026.12.12 on 14 cases. All 1578 site cases match.

#### 9zzzj. Mixlr (done)

- `adapters/mixlr.lua` and `adapters/mixlr-recording.lua`, following yt-dlp's mixlr.py: a live event's progressive stream, checked with a HEAD request and typed by its reply, or the time a coming event starts; and a recording's file.
- Checked by replay against yt-dlp 2026.12.12 on 12 cases. All 1590 site cases match.

#### 9zzzk. CloudyCDN and Backscreen (done)

- `adapters/cloudycdn.lua`, following yt-dlp's cloudycdn.py: an embed's HLS sources, posted for as the embed does, with video-only renditions marked as having no audio.
- Checked by replay against yt-dlp 2026.12.12 on 6 cases. All 1596 site cases match.

#### 9zzzl. Podchaser (done)

- `adapters/podchaser.lua`, following yt-dlp's podchaser.py: an episode's audio and details with its podcast's categories and tags, or a podcast's episodes, 100 to a page.
- Results take a `series_id` field, as yt-dlp's do.
- Checked by replay against yt-dlp 2026.12.12 on 14 cases. All 1610 site cases match.

#### 9zzzm. Stream.cz and Televize Seznam (done)

- `adapters/streamcz.lua`, following yt-dlp's streamcz.py: an episode from Seznam's GraphQL API, then its SPL playlist's TS and MP4 streams and subtitles, following a redirected playlist.
- A media item's `duration` may be `mmrl.null`, yt-dlp's None, which clears the video's duration when that format is chosen alone.
- Checked by replay against yt-dlp 2026.12.12 on 9 cases. All 1619 site cases match.

#### 9zzzn. Telewebion (done)

- `adapters/telewebion.lua`, following yt-dlp's telewebion.py: an episode from Telewebion's GraphQL API, with decimal ids turned to hex, and its channel's HLS playlist.
- Checked by replay against yt-dlp 2026.12.12 on 11 cases. All 1630 site cases match.

#### 9zzzo. whowatch (done)

- `adapters/whowatch.lua`, following yt-dlp's whowatch.py: a live broadcast's or an archive's HLS playlist, with each rendition's size and frame rate read from its address, and the API's own errors.
- Checked by replay against yt-dlp 2026.12.12 on 12 cases. All 1642 site cases match.

#### 9zzzp. href.li (done)

- `adapters/hrefli.lua`, following yt-dlp's hrefli.py: the address after href.li's question mark, handed on to whatever reads it.
- Checked by replay against yt-dlp 2026.12.12 on 3 cases. All 1645 site cases match.

#### 9zzzq. Last.fm (done)

- `adapters/lastfm.lua`, `adapters/lastfm-playlist.lua` and `adapters/lastfm-user.lua`, following yt-dlp's lastfm.py: a track page hands on the YouTube video it plays, and artist, tag and user playlist pages give their YouTube links page by page, or only the page that `?page=` names.
- Checked by replay against yt-dlp 2026.12.12 on 9 cases. A track's YouTube link is not replayed, since yt-dlp goes on to read YouTube itself. All 1654 site cases match.

#### 9zzzr. Mx3 (done)

- `adapters/mx3.lua`, `adapters/mx3-neo.lua` and `adapters/mx3-volksmusik.lua`, following yt-dlp's mx3.py: each of a track's four files that answers a HEAD request, with the genre, description and tags from the page and the rest from the track's JSON.
- Checked by replay against yt-dlp 2026.12.12 on 18 cases. All 1672 site cases match.

#### 9zzzs. 3Speak (done)

- `adapters/threespeak.lua` and `adapters/threespeak-user.lua`, following yt-dlp's threespeak.py: a video's HLS playlists from the page and from IPFS and its original file, read from the page's twice-escaped JSON, and a channel's videos.
- Checked by replay against yt-dlp 2026.12.12 on 11 cases. All 1683 site cases match.

#### 9zzzt. Audius (done)

- `adapters/audius.lua`, `adapters/audius-track.lua`, `adapters/audius-playlist.lua` and `adapters/audius-artist.lua`, following yt-dlp's audius.py: one of the API hosts that api.audius.co lists, then a track's stream, or an album's, playlist's or artist's tracks as `audius:` links, with the API's own errors.
- Checked by replay against yt-dlp 2026.12.12 on 29 cases. All 1712 site cases match.

#### 9zzzu. Palco MP3 (done)

- `adapters/palcomp3.lua`, `adapters/palcomp3-artist.lua` and `adapters/palcomp3-video.lua`, following yt-dlp's palcomp3.py: a song's HLS playlist and MP3 file, an artist's songs, and a song's YouTube video, from the site's GraphQL API. Each pattern leaves out the links the next one takes, as yt-dlp's `suitable()` does. A video hands on YouTube's watch page where yt-dlp hands on the bare id.
- A playlist's `id` may now be `mmrl.null`, for yt-dlp's `playlist_result` with no id: the playlist then has none.
- Checked by replay against yt-dlp 2026.12.12 on 13 cases. All 1725 site cases match.

#### Still to come in milestone 9

- Write adapters, most-used sites first, each with synthetic fixtures. Some large sites, YouTube among them, need site JavaScript to run before they give playable URLs. Running that safely needs a decision (an embedded JavaScript engine with the same sandbox and limits as Lua) before those adapters are built.
- Release builds of the library and CLI, and a signed adapter bundle that can update without a new library release.
- A live-site check job, kept separate from the fixture tests.

## Ground rules

- No DRM circumvention, now or later.
- Fixture tests use synthetic pages or content that may be redistributed. No captured site pages, cookies or credentials in the repository.
- The C API stays usable from C and C++. Anything the CLI can do, a host can do through the library.
