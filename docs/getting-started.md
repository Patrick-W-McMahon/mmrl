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
- `MMRL_RESULT_PLAYLIST`: a playlist, channel or search. `mmrl_result_entry(result, i)` gives each entry, which is itself a result of kind video or url, owned by the playlist.
- `MMRL_RESULT_URL`: a playlist entry that points at another page. `mmrl_result_url` gives the page; call `mmrl_discover` on it when you want it. MMRL follows url results at the top level itself, so `mmrl_discover` never returns one.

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

Each download is one format, or several streams to merge into one file of the given extension (`137+140` becomes an mp4). `options.flags` takes `MMRL_SELECT_NO_MERGE` when the host cannot merge, plus yt-dlp's `--prefer-free-formats`, `--format-sort-force`, `--video-multistreams`, `--audio-multistreams` and `--live-from-start` as `MMRL_SELECT_*` flags. `options.merge_output_format` works like `--merge-output-format`. `mmrl_selection_sorted` lists every format best first, and `mmrl_selection_json` gives the JSON that `yt-dlp -J -f ...` prints. Formats an adapter marks as DRM-protected are never selected.

### Playlists, pages and search

A long playlist may come back with only its first page. `mmrl_result_has_more` says so, and `mmrl_discover_more(instance, result, &next)` fetches the next page as a new playlist result.

A target of the form `prefix:query` searches with the adapter whose `search_prefix` is `prefix`, as yt-dlp's `ytsearch:` does. `prefix:query` returns one result, `prefixN:query` up to N (at most 10000, fetching as many pages as that takes), and `prefixall:query` the first page, to continue with `mmrl_discover_more`. `mmrl_adapter_search_prefix` lists an adapter's prefix.

### Status codes

| Status | Meaning |
| --- | --- |
| `MMRL_OK` | The result holds a video with at least one media candidate, or a playlist. |
| `MMRL_ERR_UNSUPPORTED` | No adapter handles the URL's host, and generic discovery found no media there (or is turned off, or there is no way to fetch), or no adapter offers the search prefix. |
| `MMRL_ERR_NO_MEDIA` | An adapter handled the URL but found no media. |
| `MMRL_ERR_NO_FORMAT` | `mmrl_select_formats` found no format matching the selector. |
| `MMRL_ERR_ADAPTER` | An adapter failed to load or raised an error. The message names it. |
| `MMRL_ERR_INVALID_RESULT` | An adapter returned something MMRL rejected, such as a non-http URL, an unknown field, or a url result that points back to a page already visited. |
| `MMRL_ERR_FETCH` | A request failed: no response, a timeout, a bad redirect, an adapter that required a 2xx status and got another, or no way to fetch at all. |
| `MMRL_ERR_LIMIT` | A memory, instruction, fetch-count or response-size limit was reached, or url results led more than three pages deep. |
| `MMRL_ERR_INVALID_ARGUMENT`, `MMRL_ERR_IO`, `MMRL_ERR_OUT_OF_MEMORY`, `MMRL_ERR_INTERNAL` | Bad input (including a bad format selector or sort item), an unreadable adapter directory, or an internal failure. |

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
| `timeout_ms` | 30000 | Per request, built-in transport. |
| `max_redirects` | 10 | Built-in transport. Redirects only go to http and https URLs. |

`mmrl_has_builtin_transport()` tells you whether this build has a transport. The built-in transport fetches whatever URL an adapter asks for, including addresses on your local network; adapters are trusted code, so ship only adapters you have reviewed.

### Threads

An instance is not thread-safe. Use one instance per thread, or serialize calls to it. Separate instances share nothing, and the built-in transport can serve several instances on different threads at once.

See [Lua adapters](lua-adapters.md) for writing adapters, and [Architecture](architecture.md) for how the parts fit.
