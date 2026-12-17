#ifndef MMRL_MMRL_H
#define MMRL_MMRL_H

#include <stddef.h>

#if defined(_WIN32) && defined(MMRL_BUILD_SHARED)
#define MMRL_API __declspec(dllexport)
#elif defined(_WIN32) && defined(MMRL_USE_SHARED)
#define MMRL_API __declspec(dllimport)
#elif defined(MMRL_BUILD_SHARED) && defined(__GNUC__)
#define MMRL_API __attribute__((visibility("default")))
#else
#define MMRL_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * MMRL public C API.
 *
 * Strings passed in and returned are UTF-8 and NUL-terminated. The API is
 * pre-1.0: the ABI revision changes whenever this header changes in an
 * incompatible way. Compare mmrl_abi_version() with MMRL_ABI_VERSION.
 */
#define MMRL_ABI_VERSION 3u

/* Returns the C ABI revision the library was built with. */
MMRL_API unsigned int mmrl_abi_version(void);

typedef enum mmrl_status {
    MMRL_OK = 0,
    MMRL_ERR_INVALID_ARGUMENT = 1, /* NULL pointer, bad URL or bad config. */
    MMRL_ERR_OUT_OF_MEMORY = 2,
    MMRL_ERR_IO = 3,               /* The adapter directory or a file could not be read. */
    MMRL_ERR_ADAPTER = 4,          /* An adapter failed to load or raised an error. */
    MMRL_ERR_UNSUPPORTED = 5,      /* No adapter handles the URL. */
    MMRL_ERR_FETCH = 6,            /* The fetch callback failed or is missing. */
    MMRL_ERR_LIMIT = 7,            /* A size, memory, fetch or instruction limit was hit. */
    MMRL_ERR_INVALID_RESULT = 8,   /* An adapter returned a result MMRL rejected. */
    MMRL_ERR_NO_MEDIA = 9,         /* An adapter matched but found no media. */
    MMRL_ERR_INTERNAL = 10
} mmrl_status;

/* Returns a short English description of a status code. Never NULL. */
MMRL_API const char *mmrl_status_string(mmrl_status status);

typedef enum mmrl_media_kind {
    MMRL_MEDIA_VIDEO = 1,
    MMRL_MEDIA_AUDIO = 2,
    MMRL_MEDIA_IMAGE = 3
} mmrl_media_kind;

/*
 * Fetching.
 *
 * Adapters never open network connections themselves. When an adapter asks
 * for a URL, MMRL checks the request and hands it to a transport: the host's
 * fetch callback if the config has one, otherwise the built-in transport
 * (WinHTTP on Windows, libcurl elsewhere) when the library was built with it.
 *
 * The transport reads the request from the sink and writes the response
 * into it.
 */
typedef struct mmrl_fetch_sink mmrl_fetch_sink;

/* The request. All strings stay valid for the whole callback. */
MMRL_API const char *mmrl_fetch_sink_method(const mmrl_fetch_sink *sink); /* "GET", "POST" or "HEAD". */
MMRL_API size_t mmrl_fetch_sink_request_header_count(const mmrl_fetch_sink *sink);
MMRL_API const char *mmrl_fetch_sink_request_header_name(const mmrl_fetch_sink *sink, size_t index);
MMRL_API const char *mmrl_fetch_sink_request_header_value(const mmrl_fetch_sink *sink, size_t index);
/* The request body, or NULL with *size 0 when there is none. */
MMRL_API const void *mmrl_fetch_sink_request_body(const mmrl_fetch_sink *sink, size_t *size);

/* Sets the HTTP status code of the response. Defaults to 200. */
MMRL_API void mmrl_fetch_sink_set_status(mmrl_fetch_sink *sink, int http_status);

/* Records the final URL after redirects. Optional; must be an absolute http(s) URL. */
MMRL_API mmrl_status mmrl_fetch_sink_set_final_url(mmrl_fetch_sink *sink, const char *url);

/* Adds a response header. Optional, but adapters and generic discovery read Content-Type. */
MMRL_API mmrl_status mmrl_fetch_sink_add_header(mmrl_fetch_sink *sink, const char *name, const char *value);

/* Appends body bytes. Past max_response_bytes it keeps the part that fits and returns MMRL_ERR_LIMIT; stop writing then. */
MMRL_API mmrl_status mmrl_fetch_sink_write(mmrl_fetch_sink *sink, const void *data, size_t size);

/* Describes why a request failed, for error messages. Optional. */
MMRL_API void mmrl_fetch_sink_set_error(mmrl_fetch_sink *sink, const char *message);

/*
 * Fetch callback. Return MMRL_OK after writing the response, or an error
 * status if the request could not be made. A non-2xx HTTP response is still
 * MMRL_OK: set its status code and let the adapter decide.
 */
typedef mmrl_status (*mmrl_fetch_fn)(void *user_data, const char *url, mmrl_fetch_sink *sink);

/* Returns 1 if this build has a built-in transport, 0 if hosts must supply a fetch callback. */
MMRL_API int mmrl_has_builtin_transport(void);

typedef struct mmrl_config {
    size_t struct_size;          /* Set by mmrl_config_init. */
    const char *adapter_dir;     /* Required. Trusted directory of *.lua adapters. */
    mmrl_fetch_fn fetch;         /* Optional. Your HTTP client; NULL uses the built-in transport. */
    void *fetch_user_data;
    size_t max_response_bytes;   /* Per fetch. 0 means the default (16 MiB). */
    size_t max_fetches;          /* Per discovery. 0 means the default (32). */
    size_t adapter_memory_limit; /* Per adapter. 0 means the default (64 MiB). */
    unsigned long adapter_instruction_limit; /* Per call, in thousands of VM instructions. 0 means the default (100000). */

    /* Added in ABI 3. */
    int disable_generic;           /* Nonzero: no generic discovery when no adapter matches. */
    int disable_builtin_transport; /* Nonzero: never use the built-in transport. */
    const char *user_agent;        /* Built-in transport. NULL means "mmrl/<version>". */
    const char *proxy;             /* Built-in transport, e.g. "http://proxy:3128". NULL: system setting. "": no proxy. */
    unsigned long timeout_ms;      /* Built-in transport, per request. 0 means the default (30000). */
    unsigned int max_redirects;    /* Built-in transport. 0 means the default (10). */
} mmrl_config;

/* Fills a config with defaults. Call it before setting fields. */
MMRL_API void mmrl_config_init(mmrl_config *config);

typedef struct mmrl_instance mmrl_instance;

/*
 * Creates an instance and loads every *.lua file in config->adapter_dir, in
 * file name order. When no adapter handles a URL, MMRL runs its built-in
 * generic discovery unless config->disable_generic is set. On failure *out_instance is NULL and a message is
 * available from mmrl_last_create_error() on the same thread.
 */
MMRL_API mmrl_status mmrl_create(const mmrl_config *config, mmrl_instance **out_instance);
MMRL_API void mmrl_destroy(mmrl_instance *instance);

/* Message for the most recent failed mmrl_create on this thread, or "". */
MMRL_API const char *mmrl_last_create_error(void);

/* Message for the most recent failure on this instance, or "". Valid until the next call on it. */
MMRL_API const char *mmrl_last_error(const mmrl_instance *instance);

MMRL_API size_t mmrl_adapter_count(const mmrl_instance *instance);
MMRL_API const char *mmrl_adapter_name(const mmrl_instance *instance, size_t index); /* NULL if out of range. */

/*
 * One media candidate. Fields may be added at the end in later ABI revisions.
 * Optional strings are NULL and optional numbers are 0 when unknown.
 */
typedef struct mmrl_media {
    mmrl_media_kind kind;
    const char *url;        /* Absolute http(s) URL. */
    const char *format_id;  /* Unique within a result. MMRL assigns one if the adapter does not. */
    const char *ext;        /* File extension without the dot, e.g. "mp4". */
    const char *mime_type;
    int width;
    int height;
    double bitrate_kbps;
    const char *protocol;   /* Added in ABI 3: "http", "hls" (an M3U8 playlist) or "dash" (an MPD manifest). */
} mmrl_media;

typedef struct mmrl_result mmrl_result;

/*
 * Finds media on the page at url. An instance is not thread-safe: use one
 * instance per thread, or serialize calls.
 */
MMRL_API mmrl_status mmrl_discover(mmrl_instance *instance, const char *url, mmrl_result **out_result);
MMRL_API void mmrl_result_free(mmrl_result *result);

MMRL_API const char *mmrl_result_adapter(const mmrl_result *result); /* Name of the adapter that matched, or "generic". */
MMRL_API const char *mmrl_result_url(const mmrl_result *result);     /* The URL that was discovered. */
MMRL_API const char *mmrl_result_title(const mmrl_result *result);   /* May be NULL. */
MMRL_API size_t mmrl_result_media_count(const mmrl_result *result);
MMRL_API const mmrl_media *mmrl_result_media(const mmrl_result *result, size_t index); /* NULL if out of range. */

#ifdef __cplusplus
}
#endif
#endif
