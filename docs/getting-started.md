# Getting started

MMRL is at milestone 1 of the [roadmap](roadmap.md): it loads Lua site adapters and returns media candidates through a C API. The host supplies the network transport for now, through a fetch callback. The built-in transport, downloading and the CLI come in later milestones.

## Build and test

You need CMake 3.16 or later and a C++17 compiler. Lua is included in `third_party/`, so there is nothing else to install.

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

The tests link C and C++ programs against both the static and the shared library, and run the discovery tests against local fixtures. No test uses the network.

## Pick a library form

| Use case | CMake target | Windows build artifact |
| --- | --- | --- |
| Link MMRL into your executable | `mmrl_static` | A static `.lib` |
| Load MMRL as a separate runtime dependency | `mmrl_shared` | A DLL plus its import `.lib` |

Both forms share one C header, `mmrl/mmrl.h`. MMRL is written in C++, so when you link the static library from a C program, link with your C++ toolchain (CMake does this for you). The shared library exports only the `mmrl_*` functions.

## Use the API

1. Ship a directory of trusted adapters with your application, and pass its absolute path in the config. MMRL never guesses it from the DLL location or the working directory.
2. Give MMRL a fetch callback. It is called with an absolute http(s) URL and writes the response into a sink.
3. Call `mmrl_discover` with a URL you have permission to process.
4. Read the media candidates, or handle the status code. MMRL finding a candidate does not mean a download is authorized.

```c
#include <mmrl/mmrl.h>
#include <stdio.h>

static mmrl_status fetch(void *user_data, const char *url, mmrl_fetch_sink *sink) {
    /* Make the request with your HTTP client, then: */
    /* mmrl_fetch_sink_set_status(sink, http_status); */
    /* mmrl_fetch_sink_write(sink, body, body_size); */
    (void)user_data; (void)url; (void)sink;
    return MMRL_ERR_FETCH;
}

int main(void) {
    mmrl_config config;
    mmrl_instance *mmrl = NULL;
    mmrl_result *result = NULL;
    size_t i;

    mmrl_config_init(&config);
    config.adapter_dir = "C:/Program Files/MyApp/adapters";
    config.fetch = fetch;

    if (mmrl_create(&config, &mmrl) != MMRL_OK) {
        fprintf(stderr, "%s\n", mmrl_last_create_error());
        return 1;
    }

    mmrl_status status = mmrl_discover(mmrl, "https://video.example.com/watch/42", &result);
    if (status == MMRL_OK) {
        printf("%s\n", mmrl_result_title(result) ? mmrl_result_title(result) : "(no title)");
        for (i = 0; i < mmrl_result_media_count(result); ++i) {
            const mmrl_media *m = mmrl_result_media(result, i);
            printf("%s %dx%d %s\n", m->format_id, m->width, m->height, m->url);
        }
        mmrl_result_free(result);
    } else {
        fprintf(stderr, "%s: %s\n", mmrl_status_string(status), mmrl_last_error(mmrl));
    }

    mmrl_destroy(mmrl);
    return 0;
}
```

### Status codes

| Status | Meaning |
| --- | --- |
| `MMRL_OK` | The result holds at least one media candidate. |
| `MMRL_ERR_UNSUPPORTED` | No adapter handles the URL's host. Generic discovery arrives in milestone 2. |
| `MMRL_ERR_NO_MEDIA` | An adapter handled the URL but found no media. |
| `MMRL_ERR_ADAPTER` | An adapter failed to load or raised an error. The message names it. |
| `MMRL_ERR_INVALID_RESULT` | An adapter returned something MMRL rejected, such as a non-http URL. |
| `MMRL_ERR_FETCH` | The fetch callback failed, or there is none. |
| `MMRL_ERR_LIMIT` | A memory, instruction, fetch-count or response-size limit was reached. |
| `MMRL_ERR_INVALID_ARGUMENT`, `MMRL_ERR_IO`, `MMRL_ERR_OUT_OF_MEMORY`, `MMRL_ERR_INTERNAL` | Bad input, an unreadable adapter directory, or an internal failure. |

`mmrl_last_error` gives a readable message for the instance's last failure, and `mmrl_last_create_error` does the same for `mmrl_create` on the calling thread.

### Limits

Each field of `mmrl_config` left at 0 uses its default.

| Field | Default | Applies to |
| --- | --- | --- |
| `max_response_bytes` | 16 MiB | Each fetched response |
| `max_fetches` | 32 | Each `mmrl_discover` call |
| `adapter_memory_limit` | 64 MiB | Each adapter's Lua state |
| `adapter_instruction_limit` | 100,000 (thousands of Lua VM instructions) | Each call into an adapter |

### Threads

An instance is not thread-safe. Use one instance per thread, or serialize calls to it. Separate instances share nothing.

See [Lua adapters](lua-adapters.md) for writing adapters, and [Architecture](architecture.md) for how the parts fit.
