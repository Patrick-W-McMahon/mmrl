# Getting started

MMRL is at milestone 2 of the [roadmap](roadmap.md): it loads Lua site adapters, fetches pages with its built-in transport or a host callback, finds media on sites with no adapter, and returns media candidates through a C API. Downloading and the CLI come in later milestones.

## Build and test

You need CMake 3.16 or later and a C++17 compiler. Lua is included in `third_party/`.

The built-in transport uses WinHTTP on Windows, which comes with the system. On Linux and macOS it uses libcurl: macOS ships it, and on Debian or Ubuntu install `libcurl4-openssl-dev`. Without libcurl, MMRL builds with no transport and the host must pass a fetch callback. `-DMMRL_TRANSPORT=CURL`, `WINHTTP` or `NONE` picks one yourself.

On Windows, from the repository root with Visual Studio's C++ tools:

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Use a separate build directory and `-A Win32` for x86.

On Linux or macOS:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

The tests link C and C++ programs against both the static and the shared library, and run the discovery tests against local fixtures. The transport test starts a small HTTP server on 127.0.0.1 and talks to it through the built-in transport; it is skipped in a build with no transport. No test leaves the machine.

The build also makes the `mmrl` program (`build/mmrl`, or `build\Release\mmrl.exe` on Windows). It takes yt-dlp's options, reads configuration files named `mmrl.conf` in the places yt-dlp looks for its own, and downloads the way yt-dlp does. It loads site adapters from the folder named in `MMRL_ADAPTER_DIR`, or from an `adapters` folder next to the program; with neither, it uses the built-in generic adapter.

```sh
build/mmrl --help
build/mmrl -o "%(title)s.%(ext)s" https://example.com/media/clip.mp4
```

## Pick a library form

| Use case | CMake target | Windows build artifact |
| --- | --- | --- |
| Link MMRL into your executable | `mmrl_static` | A static `.lib` |
| Load MMRL as a separate runtime dependency | `mmrl_shared` | A DLL plus its import `.lib` |

Both forms share one C header, `mmrl/mmrl.h`. MMRL is written in C++, so when you link the static library from a C program, link with your C++ toolchain (CMake does this for you). The shared library exports only the `mmrl_*` functions.

## Use the API

1. Ship a directory of trusted adapters with your application, and pass its absolute path in the config. MMRL never guesses it from the DLL location or the working directory.
2. Let MMRL fetch with its built-in transport, or give it a fetch callback that uses your own HTTP client. A callback is called with an absolute http(s) URL, can read the request's method, headers and body from the sink, and writes the response into the sink.
3. Call `mmrl_discover` with a URL you have permission to process, or a search such as `"catsearch5:cats"`. If no adapter lists the URL's host, MMRL runs generic discovery on the page.
4. Read the result, or handle the status code. MMRL finding a candidate does not mean a download is authorized.

```c
#include <mmrl/mmrl.h>
#include <stdio.h>

int main(void) {
    mmrl_config config;
    mmrl_instance *mmrl = NULL;
    mmrl_result *result = NULL;
    size_t i;

    mmrl_config_init(&config);
    config.adapter_dir = "C:/Program Files/MyApp/adapters";
    config.user_agent = "MyApp/1.0"; /* Optional; the built-in transport is used because config.fetch is NULL. */

    if (mmrl_create(&config, &mmrl) != MMRL_OK) {
        fprintf(stderr, "%s\n", mmrl_last_create_error());
        return 1;
    }

    mmrl_status status = mmrl_discover(mmrl, "https://video.example.com/watch/42", &result);
    if (status == MMRL_OK) {
        printf("%s (%s)\n", mmrl_result_title(result) ? mmrl_result_title(result) : "(no title)",
               mmrl_result_adapter(result));
        for (i = 0; i < mmrl_result_media_count(result); ++i) {
            const mmrl_media *m = mmrl_result_media(result, i);
            printf("%s %s %dx%d %s\n", m->format_id, m->protocol, m->width, m->height, m->url);
        }
        mmrl_result_free(result);
    } else {
        fprintf(stderr, "%s: %s\n", mmrl_status_string(status), mmrl_last_error(mmrl));
    }

    mmrl_destroy(mmrl);
    return 0;
}
```

To use your own HTTP client, set `config.fetch` to a callback:

```c
static mmrl_status fetch(void *user_data, const char *url, mmrl_fetch_sink *sink) {
    /* Read mmrl_fetch_sink_method, the request headers and body, make the request, then: */
    /* mmrl_fetch_sink_set_status(sink, http_status); */
    /* mmrl_fetch_sink_add_header(sink, "Content-Type", content_type); */
    /* mmrl_fetch_sink_set_final_url(sink, url_after_redirects); */
    /* mmrl_fetch_sink_write(sink, body, body_size); */
    return MMRL_OK;
}
```

A non-2xx response is still `MMRL_OK` from the callback; return an error status only when no response arrived, and say why with `mmrl_fetch_sink_set_error`.

### Results

`mmrl_result_get_kind` says what came back:

- `MMRL_RESULT_VIDEO`: one item. `mmrl_result_media` lists its candidates. Audio-only items count as videos, as in yt-dlp.
- `MMRL_RESULT_PLAYLIST`: a playlist, channel or search. `mmrl_result_entry(result, i)` gives each entry, which is itself a result of kind video, url or empty, owned by the playlist.
- `MMRL_RESULT_URL`: a playlist entry that points at another page. `mmrl_result_url` gives the page; call `mmrl_discover` on it when you want it. `mmrl_result_temp_id` (ABI 32) gives the id its adapter reads from that URL, which yt-dlp prints for a flat entry that gives no id. MMRL follows url results at the top level itself, so `mmrl_discover` never returns one.
- `MMRL_RESULT_EMPTY` (ABI 29): a playlist entry the site lists with nothing in it, as yt-dlp's `None` entry. It has no fields; keep its place when you number the entries.

Read metadata with `mmrl_result_string(result, "uploader")` and `mmrl_result_number(result, "duration", &value)`; both take the field names in [Lua adapters](lua-adapters.md#metadata), plus the ones MMRL adds, such as `upload_date`, `webpage_url` and `extractor`.

`mmrl_result_json` gives the whole result as JSON in the shape of `yt-dlp -J`: `formats` with yt-dlp's field names and protocols, worst first as yt-dlp lists them, `thumbnails`, `entries` with `_type`, and the derived fields. The string belongs to the result.

### Choosing formats

`mmrl_select_formats` picks what to download from a video result, with yt-dlp's `-f` selector language and `-S` sort keys:

```c
mmrl_select_options options;
mmrl_selection *selection = NULL;
mmrl_select_options_init(&options);
options.format = "bv*[height<=1080]+ba/b";   /* NULL for yt-dlp's default, bestvideo*+bestaudio/best */
options.format_sort = "res,codec:h264";      /* NULL for yt-dlp's default order */
if (mmrl_select_formats(mmrl, result, &options, &selection) == MMRL_OK) {
    size_t i, s;
    for (i = 0; i < mmrl_selection_count(selection); ++i) {
        printf("%s -> .%s\n", mmrl_selection_format_id(selection, i), mmrl_selection_ext(selection, i));
        for (s = 0; s < mmrl_selection_stream_count(selection, i); ++s) {
            printf("  %s\n", mmrl_selection_stream(selection, i, s)->url);
        }
    }
    mmrl_selection_free(selection);
}
```

Each download is one format, or several streams to merge into one file of the given extension (`137+140` becomes an mp4). `options.flags` takes `MMRL_SELECT_NO_MERGE` when the host cannot merge, plus yt-dlp's `--prefer-free-formats`, `--format-sort-force`, `--video-multistreams`, `--audio-multistreams` and `--live-from-start` as `MMRL_SELECT_*` flags. For `--live-from-start`, also set `live_from_start` in `mmrl_config` (ABI 31), so adapters offer the formats that download a live stream from its start; with the flag, a live video keeps only those. `options.merge_output_format` works like `--merge-output-format`. `mmrl_selection_sorted` lists every format best first, and `mmrl_selection_json` gives the JSON that `yt-dlp -J -f ...` prints. Formats an adapter marks as DRM-protected are never selected.

### Downloading

`mmrl_download_selection` downloads one of a selection's downloads to disk, over HTTP, HLS, DASH or Smooth Streaming, and names the file with an output template, as `yt-dlp -o` does:

```c
static int on_progress(void *user_data, const mmrl_progress *p) {
    if (p->status == MMRL_PROGRESS_DOWNLOADING && p->total_bytes) {
        printf("\r%s %5.1f%%", p->filename, 100.0 * (double)p->downloaded_bytes / (double)p->total_bytes);
    }
    return 0; /* Nonzero stops the download; the next call resumes it. */
}

mmrl_download_options options;
mmrl_download *download = NULL;
mmrl_download_options_init(&options);
options.output_template = "%(title)s [%(id)s].%(ext)s"; /* NULL means the same default */
options.output_dir = "Videos";                         /* yt-dlp's -P */
options.progress = on_progress;
if (mmrl_download_selection(mmrl, selection, 0, &options, &download) == MMRL_OK) {
    printf("\nsaved %s\n", mmrl_download_filename(download));
    mmrl_download_free(download);
}
```

How it behaves, as in yt-dlp:

- Data goes to `<name>.part` and is renamed when complete. An existing `.part` file is continued with a range request; `MMRL_DOWNLOAD_NO_CONTINUE` starts over and `MMRL_DOWNLOAD_NO_PART` writes to the final name directly.
- A file that is already there is not downloaded again; the callback gets `MMRL_PROGRESS_ALREADY_DOWNLOADED`. `MMRL_DOWNLOAD_FORCE_OVERWRITES` replaces it.
- `retries` (default 10) covers network errors, 5xx, 408 and 429 answers and connections that end early. `fragment_retries` (default 10) does the same per fragment. A fragment that still fails is left out, unless `MMRL_DOWNLOAD_ABORT_ON_UNAVAILABLE_FRAGMENT` is set. Fragment downloads keep their place in a `.ytdl` file and resume from it.
- `rate_limit` (bytes per second), `http_chunk_size`, `min_filesize` and `max_filesize` work like `-r`, `--http-chunk-size`, `--min-filesize` and `--max-filesize`; a file outside the size limits gives `MMRL_ERR_LIMIT`. `stall_timeout_ms` (default 20 seconds) ends a connection that stops sending, with the built-in transport.
- `MMRL_DOWNLOAD_RESTRICT_FILENAMES`, `MMRL_DOWNLOAD_WINDOWS_FILENAMES` and `MMRL_DOWNLOAD_NO_WINDOWS_FILENAMES` match yt-dlp's filename options. Templates take yt-dlp's fields and syntax, including `%(field>%Y-%m-%d)s`, `%(a,b)s`, `%(a|default)s` and `%(field.key)s`.
- HLS segments encrypted with AES-128 are decrypted when the playlist itself serves the key. Formats marked DRM-protected, and HLS that uses SAMPLE-AES or another method, give `MMRL_ERR_UNSUPPORTED`; MMRL does not break DRM.
- Live HLS streams are followed until they end or the callback stops them.

A download of several streams (`137+140`) saves each stream as its own file, named as yt-dlp names them (`Title [id].f137.mp4`, `Title [id].f140.m4a`). `mmrl_download_needs_merge` is then 1, `mmrl_download_file` lists the stream files, and `mmrl_download_filename` is the name the merged file should take. `mmrl_postprocess` merges them. `mmrl_prepare_filename` gives the file name a download would use without downloading anything; free it with `mmrl_free_string`.

#### Files beside the video

The flags that write yt-dlp's other files are set on the download, and the subtitle choice on the selection:

```c
mmrl_select_options so;
mmrl_select_options_init(&so);
so.flags = MMRL_SELECT_WRITE_SUBS;    /* --write-subs; MMRL_SELECT_WRITE_AUTO_SUBS for captions */
so.sub_langs = "en.*,ja";             /* --sub-langs */
/* ... mmrl_select_formats(mmrl, result, &so, &selection) ... */

options.flags = MMRL_DOWNLOAD_WRITE_THUMBNAIL | MMRL_DOWNLOAD_WRITE_INFO_JSON | MMRL_DOWNLOAD_WRITE_DESCRIPTION;
options.convert_subs = "srt";         /* --convert-subs */
options.convert_thumbnails = "jpg";   /* --convert-thumbnails */
```

- They are written before the media, in yt-dlp's order, with yt-dlp's names (`Title [id].en.vtt`, `Title [id].info.json`). `output_templates` and `output_paths` take yt-dlp's typed `-o` and `-P` values, such as `"subtitle:subs/%(title)s.%(ext)s"` or `"temp:/tmp/dl"`; files that belong somewhere else are moved there by `mmrl_postprocess`.
- `MMRL_DOWNLOAD_SKIP_DOWNLOAD` writes only these files. `MMRL_DOWNLOAD_NO_OVERWRITES` keeps files that are there, and `MMRL_DOWNLOAD_WRITE_LINK` (or the `.url`, `.webloc` and `.desktop` flags) writes an internet shortcut.
- `convert_subs` and `convert_thumbnails` run ffmpeg (found as `ffmpeg_location` says) before the media; `MMRL_DOWNLOAD_KEEP_VIDEO` keeps the files they replace. When one fails, nothing more is downloaded and the status is `MMRL_ERR_POSTPROCESS`.
- `mmrl_download_info_json` gives the info dictionary as yt-dlp's `--print-json` prints it.

The callback gets `downloaded_bytes`, `total_bytes` (0 when unknown) or `total_bytes_estimate`, `fragment_index` and `fragment_count`, `elapsed`, `speed` and `eta` (both -1 when unknown), and which stream of how many. It runs at most every 100 ms, plus once per fragment and once when a file is finished. Returning nonzero stops the download with `MMRL_ERR_CANCELLED` and keeps the partial file for the next call.

### Post-processing

`mmrl_postprocess` runs yt-dlp's post-processing on a finished download. It merges several streams into one file, applies the fixups the download needs, then extracts audio, remuxes or recodes, embeds subtitles, metadata and the thumbnail, and moves every file to where it belongs, in yt-dlp's order. ffmpeg and ffprobe run as programs found on `PATH`, or where `ffmpeg_location` says (a directory or the program); MMRL does not link them.

```c
static void on_log(void *user_data, mmrl_log_level level, const char *message) {
    if (level != MMRL_LOG_DEBUG) fprintf(stderr, "%s\n", message);
}

mmrl_postprocess_options pp;
mmrl_postprocess_options_init(&pp);
pp.flags = MMRL_PP_EXTRACT_AUDIO | MMRL_PP_EMBED_METADATA; /* -x --embed-metadata */
pp.audio_format = "mp3";                                     /* --audio-format */
pp.log = on_log;
if (mmrl_postprocess(mmrl, download, &pp) == MMRL_OK) {
    printf("final file: %s\n", mmrl_download_filename(download));
}
```

- Options follow yt-dlp's: `audio_quality` (`--audio-quality`), `remux_video` and `recode_video` (which can't be used together), `fixup` (`--fixup`), and `postprocessor_args`, an array of `--postprocessor-args` values such as `"Merger+ffmpeg_o1:-metadata comment=x"`.
- Flags: `MMRL_PP_EXTRACT_AUDIO`, `MMRL_PP_KEEP_VIDEO` (`-k`), `MMRL_PP_NO_POST_OVERWRITES`, `MMRL_PP_EMBED_METADATA` and `MMRL_PP_EMBED_CHAPTERS`.
- `MMRL_PP_EMBED_SUBS` and `MMRL_PP_EMBED_THUMBNAIL` embed the files the download wrote, so download with `MMRL_SELECT_WRITE_SUBS` and `MMRL_DOWNLOAD_WRITE_THUMBNAIL`, as yt-dlp's `--embed-subs` and `--embed-thumbnail` turn those on. The files are deleted once embedded unless `MMRL_PP_KEEP_SUBS` or `MMRL_PP_KEEP_THUMBNAIL` says they were wanted too.
- With `MMRL_PP_EMBED_METADATA`, an info JSON that was written is attached to mkv and mka files. `MMRL_PP_EMBED_INFO_JSON` attaches one even when none was written, and `MMRL_PP_NO_EMBED_INFO_JSON` never does.
- The log callback gets the lines yt-dlp prints, its warnings, and at `MMRL_LOG_DEBUG` the command lines and program output that `--verbose` shows.
- The hook gets each postprocessor's name (`"Merger"`, `"ExtractAudio"`) when it starts and finishes, and is polled while a program runs; returning nonzero stops the program and gives `MMRL_ERR_CANCELLED`.
- Files a step replaces are deleted unless `MMRL_PP_KEEP_VIDEO` is set. Afterwards `mmrl_download_filename` is the final file, `mmrl_download_file` lists it alone, and `mmrl_download_needs_merge` is 0. When the merged file is already there, the next `mmrl_download_selection` finds it and downloads nothing.
- A merge with no ffmpeg fails with `MMRL_ERR_POSTPROCESS`, as yt-dlp does; a fixup with no ffmpeg only warns.

#### Chapters, SponsorBlock, metadata and comments

- `remove_chapters` takes `--remove-chapters` values: a regex on chapter titles, or a time range starting with `*` such as `"*1:00-1:30"`. `MMRL_PP_FORCE_KEYFRAMES_AT_CUTS` re-encodes so cuts land exactly, and `MMRL_PP_SPLIT_CHAPTERS` writes one file per chapter, named by the `"chapter"` output template.
- SponsorBlock is chosen on the selection: `sponsorblock_mark` and `sponsorblock_remove` take category names such as `"sponsor"`, `"intro"` or `"all"`, and `sponsorblock_api` replaces `https://sponsor.ajay.app`. Marked segments become chapters titled by `sponsorblock_chapter_title` on the post-processing options; removed ones are cut out. As in yt-dlp, only YouTube videos are looked up.
- `metadata_actions` on the selection takes `--parse-metadata` (`parse`) and `--replace-in-metadata` (`fields`, `regex`, `replace`) rules, each run at the stage its `WHEN:` prefix names.
- `MMRL_PP_XATTRS` writes yt-dlp's `--xattrs` attributes.
- `MMRL_SELECT_GET_COMMENTS` asks the adapter's `comments` function for comments, as `--write-comments` does; they go into `comments` and `comment_count` and so into the info JSON.

### Playlists, pages and search

A long playlist may come back with only its first page. `mmrl_result_has_more` says so, and `mmrl_discover_more(instance, result, &next)` fetches the next page as a new playlist result. An entry of kind `MMRL_RESULT_URL` is discovered with `mmrl_discover_entry(instance, entry, &video)`, which keeps the fields of an entry the adapter marked `transparent`, as yt-dlp does.

A target of the form `prefix:query` searches with the adapter whose `search_prefix` is `prefix`, as yt-dlp's `ytsearch:` does. `prefix:query` asks for one result, `prefixN:query` for up to N (at most 10000) and `prefixall:query` for all of them. Each returns the first page, to continue with `mmrl_discover_more`; for a count, the pages end once they hold N entries. (Before ABI 29, a count came back complete in one result.) `mmrl_adapter_search_prefix` lists an adapter's prefix.

### Status codes

| Status | Meaning |
| --- | --- |
| `MMRL_OK` | The result holds a video with at least one media candidate, or a playlist. A video in a playlist's entries may have none. |
| `MMRL_ERR_UNSUPPORTED` | No adapter handles the URL's host, and generic discovery found no media there (or is turned off, or there is no way to fetch), or no adapter offers the search prefix. For a download: the format is DRM-protected or uses encryption MMRL does not handle. |
| `MMRL_ERR_NO_MEDIA` | An adapter handled the URL but found no media. |
| `MMRL_ERR_NOTHING` | An adapter called `mmrl.returned_nothing()`, as a yt-dlp extractor that returns None. The message is the warning yt-dlp prints for it; yt-dlp's run ends with no error. (ABI 33) |
| `MMRL_ERR_NO_FORMAT` | `mmrl_select_formats` found no format matching the selector. |
| `MMRL_ERR_ADAPTER` | An adapter failed to load or raised an error. The message names it. |
| `MMRL_ERR_INVALID_RESULT` | An adapter returned something MMRL rejected, such as a non-http URL, an unknown field, or a url result that points back to a page already visited. |
| `MMRL_ERR_FETCH` | A request failed: no response, a timeout, a bad redirect, an adapter that required a 2xx status and got another, or no way to fetch at all. |
| `MMRL_ERR_LIMIT` | A memory, instruction, fetch-count or response-size limit was reached, url results led more than three pages deep, or a download was outside `min_filesize` or `max_filesize`. |
| `MMRL_ERR_CANCELLED` | The progress callback stopped a download, or the post-processing hook stopped post-processing. |
| `MMRL_ERR_POSTPROCESS` | ffmpeg or ffprobe failed, was missing for a merge, or was given an unsafe extension. The message says which. |
| `MMRL_ERR_COOKIES` | The cookie file given to `mmrl_load_cookies` or `mmrl_set_cookie_file` is not a Netscape format cookie file. The message is yt-dlp's. |
| `MMRL_ERR_INVALID_ARGUMENT`, `MMRL_ERR_IO`, `MMRL_ERR_OUT_OF_MEMORY`, `MMRL_ERR_INTERNAL` | Bad input (including a bad format selector or sort item), an unreadable adapter directory or a download file that cannot be written, or an internal failure. |

`mmrl_last_error` gives a readable message for the instance's last failure, and `mmrl_last_create_error` does the same for `mmrl_create` on the calling thread.

### Limits

Each field of `mmrl_config` left at 0 uses its default.

| Field | Default | Applies to |
| --- | --- | --- |
| `max_response_bytes` | 16 MiB | Each fetched response |
| `max_fetches` | 32 | Each `mmrl_discover` or `mmrl_discover_more` call |
| `adapter_memory_limit` | 64 MiB | Each adapter's Lua state |
| `adapter_instruction_limit` | 100,000 (thousands of Lua VM instructions) | Each call into an adapter |

### Transport and discovery settings

| Field | Default | Meaning |
| --- | --- | --- |
| `fetch`, `fetch_user_data` | none | Your HTTP client. When set, the built-in transport is not used. |
| `disable_builtin_transport` | 0 | Nonzero: never use the built-in transport, even with no callback. |
| `disable_generic` | 0 | Nonzero: no generic discovery; unknown hosts give `MMRL_ERR_UNSUPPORTED`. |
| `user_agent` | `mmrl/<version>` | The built-in transport's User-Agent. Adapters can override it per request. |
| `proxy` | the system setting | `host:port` or `http://host:port`. An empty string means no proxy. |
| `timeout_ms` | 30000 | Per request, built-in transport. Downloads use `stall_timeout_ms` from their options instead, so a long file is not cut off. |
| `max_redirects` | 10 | Built-in transport. Redirects only go to http and https URLs, and a chain stops when it would reach the same URL a fifth time, as in yt-dlp. |

### Request headers

Every request an instance makes carries its headers: by default a User-Agent (`config.user_agent`), or the list given to `mmrl_set_http_headers`, as yt-dlp's `--add-header`. A header the request sets itself, such as an adapter's `Referer`, wins. The `mmrl` command gives yt-dlp's default headers, with a browser User-Agent.

```c
const char *headers[] = { "Accept-Language", "fr", "X-Api-Key", "1234" };
mmrl_set_http_headers(instance, headers, 2);
```

Each format in a selection's JSON lists the headers its download sends, as yt-dlp's `http_headers`: the instance's headers with the format's own (or the video's) over them. MMRL's downloader, ffmpeg and external downloaders send them.

### Cookies

Each instance keeps the cookies that servers set and sends them back with later requests, following Python's cookiejar rules as yt-dlp does. With the built-in transport, each request of a redirect chain gets the cookies for its own URL. With your own fetch callback, the first request gets the cookies for its URL and the cookies of the last response are kept; your client should not keep cookies of its own.

```c
/* --cookies cookies.txt: read now, write back when done. */
if (mmrl_load_cookies(instance, "cookies.txt", my_log, NULL) != MMRL_OK)
    fprintf(stderr, "%s\n", mmrl_last_error(instance));
/* ... discover and download ... */
mmrl_save_cookies(instance, "cookies.txt");
```

A file that doesn't exist is not an error. `mmrl_set_cookie_file` names a file to read only when the cookies are first needed, as the `mmrl` command does.

Each format in a selection's JSON has yt-dlp's `cookies` field when the instance has cookies for its URL. ffmpeg and external downloaders are given the cookies too. wget and aria2c read them from a file: the one `mmrl_set_cookie_file` named, which is written first, or a temporary file that is removed afterwards. As in yt-dlp, writing a cookie file gives session cookies an expiry of 0, so they are not sent after that.

### Signing in

Adapters for sites with accounts sign in once per instance, before their first discovery, as yt-dlp's extractors do. Give the login with `mmrl_set_login`: a username and password, `use_netrc` with an optional `netrc_location` (a `.netrc` file, or a folder that holds one; the home folder by default), or a `netrc_command` whose output is read as a `.netrc` file (`{}` in it becomes the site's machine name). `twofactor` and `video_password` are passed on to the adapter, and `prompt` asks the user for a two-factor code that wasn't given.

```c
mmrl_set_log(instance, my_log, NULL); /* "[site] Signing in as alice" and the like */
mmrl_login_options login;
mmrl_login_options_init(&login);
login.username = "alice";
login.password = password;
mmrl_set_login(instance, &login);
/* Optional: sign in now, so its messages come before your own. mmrl_discover does it otherwise. */
if (mmrl_initialize(instance, url) != MMRL_OK) fprintf(stderr, "%s\n", mmrl_last_error(instance));
```

`mmrl_has_builtin_transport()` tells you whether this build has a transport. The built-in transport fetches whatever URL an adapter asks for, including addresses on your local network; adapters are trusted code, so ship only adapters you have reviewed.

### Cache

Some adapters keep what they learn between runs, such as a site's API key, in yt-dlp's cache: one JSON file per entry. The cache is off until you name a folder with `mmrl_set_cache_dir(instance, dir)`; `NULL` turns it off again. The `mmrl` command uses `~/.cache/mmrl` (under `$XDG_CACHE_HOME` when set). `mmrl_remove_cache(instance, &existed)` removes the folder, and refuses one whose name holds neither `cache` nor `tmp`, as yt-dlp does.

### Threads

An instance is not thread-safe. Use one instance per thread, or serialize calls to it. Separate instances share nothing, and the built-in transport can serve several instances on different threads at once.

See [Lua adapters](lua-adapters.md) for writing adapters, and [Architecture](architecture.md) for how the parts fit.
