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
#define MMRL_ABI_VERSION 34u

/* Returns the C ABI revision the library was built with. */
MMRL_API unsigned int mmrl_abi_version(void);

/* Returns the library version, e.g. "0.7.0". */
MMRL_API const char *mmrl_version(void);

typedef enum mmrl_status {
    MMRL_OK = 0,
    MMRL_ERR_INVALID_ARGUMENT = 1, /* NULL pointer, bad URL or bad config. */
    MMRL_ERR_OUT_OF_MEMORY = 2,
    MMRL_ERR_IO = 3,               /* The adapter directory or a file could not be read. */
    MMRL_ERR_ADAPTER = 4,          /* An adapter failed to load or raised an error. */
    MMRL_ERR_UNSUPPORTED = 5,      /* No adapter handles the URL or search prefix. */
    MMRL_ERR_FETCH = 6,            /* The fetch callback failed or is missing. */
    MMRL_ERR_LIMIT = 7,            /* A size, memory, fetch or instruction limit was hit. */
    MMRL_ERR_INVALID_RESULT = 8,   /* An adapter returned a result MMRL rejected. */
    MMRL_ERR_NO_MEDIA = 9,         /* An adapter matched but found no media. */
    MMRL_ERR_INTERNAL = 10,
    MMRL_ERR_NO_FORMAT = 11,       /* Added in ABI 5: no format matches the format selector. */
    MMRL_ERR_CANCELLED = 12,       /* Added in ABI 6: the progress callback asked to stop. */
    MMRL_ERR_POSTPROCESS = 13,     /* Added in ABI 7: ffmpeg is missing, or a postprocessor failed. */
    MMRL_ERR_DOWNLOAD = 14,        /* Added in ABI 10: the download failed; the error reads as yt-dlp's downloader reports it. */
    MMRL_ERR_THROTTLED = 15,       /* Added in ABI 12: the download stayed below throttled_rate; discover the media again and retry. */
    MMRL_ERR_COOKIES = 16,         /* Added in ABI 18: the cookie file could not be loaded; see mmrl_load_cookies. */
    MMRL_ERR_NOTHING = 17          /* Added in ABI 33: the adapter returned nothing, as a yt-dlp extractor that returns None.
                                      mmrl_last_error gives the warning yt-dlp prints; yt-dlp counts it as no error. */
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

/* Added in ABI 10: how long to wait before a retry, as yt-dlp's --retry-sleep. */
typedef enum mmrl_retry_sleep_kind {
    MMRL_RETRY_SLEEP_NONE = 0,   /* Retry at once. */
    MMRL_RETRY_SLEEP_LINEAR = 1, /* start + step * n seconds before retry n + 1. */
    MMRL_RETRY_SLEEP_EXP = 2     /* start * step ^ n seconds before retry n + 1. */
} mmrl_retry_sleep_kind;

typedef struct mmrl_retry_sleep {
    mmrl_retry_sleep_kind kind;
    double start;
    double step;
    double limit; /* The longest wait. Negative: no limit. */
} mmrl_retry_sleep;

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

    /* Added in ABI 12. */
    int ignore_dynamic_mpd; /* Nonzero: mmrl.mpd_formats finds no formats in a live ("dynamic") DASH manifest, as --ignore-dynamic-mpd. */
    int hls_split_discontinuity; /* Nonzero: mmrl.m3u8_formats makes one format for each part of a playlist between
                                    #EXT-X-DISCONTINUITY tags, fetching the playlists a master playlist names, as
                                    --hls-split-discontinuity. */

    /* Added in ABI 13. */
    int keep_videos_without_media; /* Nonzero: a video that an adapter returns with no media is still a result, as
                                      yt-dlp keeps a video with no formats (an upcoming live stream, for example),
                                      instead of failing with MMRL_ERR_NO_MEDIA. */

    /* Added in ABI 14. */
    /* Built-in transport: called with each line of each request and response, in the
       format Python's http.client prints at debug level 1 ("send: b'GET ...'",
       "reply: 'HTTP/1.1 200 OK\\r\\n'", "header: Name: value"), as --print-traffic.
       It may be called from several threads at once while fragments download. */
    void (*traffic)(void *user_data, const char *line);
    void *traffic_user_data;

    /* Added in ABI 22. All for the built-in transport. */
    int no_check_certificate;  /* Nonzero: accept any server certificate, as --no-check-certificate. */
    const char *source_address; /* The local IP address to connect from, as --source-address ("0.0.0.0" for -4,
                                   "::" for -6). Only server addresses of its family are tried. The WinHTTP
                                   transport cannot do this: mmrl_create fails with MMRL_ERR_INVALID_ARGUMENT. */
    const char *client_certificate;          /* A PEM file with the client certificate, and its key unless
                                                client_certificate_key names another. On Windows (WinHTTP): a
                                                PKCS#12 file, or a PEM certificate whose key is installed in the
                                                user's Personal store; a separate key file cannot be used. */
    const char *client_certificate_key;      /* Its private key file, when it is not in client_certificate. */
    const char *client_certificate_password; /* The key's password, when it is encrypted. */

    /* Added in ABI 23. */
    int enable_file_urls; /* Nonzero: file: URLs are read from local files, as --enable-file-urls. Off, they fail.
                             data: URLs are always read, with any transport or fetch callback. */

    /* Added in ABI 24. */
    int ignore_no_formats_error; /* Nonzero: when an adapter finds a video without media (a post whose video is
                                    still processing, for example), it warns and returns the video instead of
                                    failing with MMRL_ERR_NO_MEDIA, as yt-dlp's --ignore-no-formats-error. Such a
                                    video is a result only with keep_videos_without_media. */

    /* Added in ABI 25. */
    int no_playlist; /* Nonzero: a URL that names both a video and the playlist it is in gives just the video, as
                        yt-dlp's --no-playlist. Off, adapters give the playlist and say so. */
    int age_limit;   /* The viewer's age, for adapters that ask a site to hide what is not suitable for it, as
                        yt-dlp's --age-limit. -1, which mmrl_config_init sets, means no limit. */
    /* Added in ABI 26. */
    int want_subtitles; /* Nonzero: the host will write or list subtitles, so adapters also fetch subtitles that
                           cost a request of their own, as yt-dlp's extract_subtitles does with --write-subs or
                           --list-subs. Off, such adapters leave subtitles out. */
    /* Added in ABI 27. */
    int no_check_formats; /* Nonzero: adapters that test a media URL before they offer it, as some yt-dlp
                             extractors do unless check_formats is False, offer it untested (--no-check-formats). */
    /* Added in ABI 28. */
    const char *extractor_args; /* yt-dlp's --extractor-args, as JSON: an object of lowercase adapter keys, each an
                                   object of argument names to lists of strings, such as
                                   {"soundcloud": {"formats": ["http_*", "hls_opus"]}}. NULL: none. */
    int extractor_retries; /* How many times an adapter retries a request the site refused for now (HTTP 429 from
                              SoundCloud, for example), as --extractor-retries. mmrl_config_init sets 3. Negative:
                              no limit. */
    mmrl_retry_sleep retry_sleep_extractor; /* How long to wait before each of those retries, as --retry-sleep
                                               extractor:EXPR. mmrl_config_init sets none. */
    /* Added in ABI 31. */
    int live_from_start; /* Nonzero: adapters offer a live stream's formats that download from its start, where the
                            site has them, as yt-dlp's --live-from-start. Pass MMRL_SELECT_LIVE_FROM_START to
                            mmrl_select as well. */
    /* Added in ABI 34. */
    double (*clock)(void *user_data); /* Optional: the time adapters read with mmrl.time(), in seconds since
                                         1970-01-01 UTC, such as a fixed time for tests. NULL: the system clock. */
    void *clock_user_data;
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
/* The adapter's search prefix, e.g. "exsearch", or NULL if it offers no search. Added in ABI 4. */
MMRL_API const char *mmrl_adapter_search_prefix(const mmrl_instance *instance, size_t index);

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
    const char *protocol;   /* Added in ABI 3: "http", "hls" (an M3U8 playlist), "dash" (an MPD manifest),
                               "ism" (Smooth Streaming) or "mhtml" (a storyboard: images of thumbnails). */

    /* Added in ABI 4. */
    const char *vcodec;     /* E.g. "avc1.64001F", or "none" for no video stream. */
    const char *acodec;     /* E.g. "mp4a.40.2", or "none" for no audio stream. */
    double fps;
    double abr_kbps;        /* Audio bitrate. bitrate_kbps is the total. */
    double vbr_kbps;        /* Video bitrate. */
    int asr;                /* Audio sample rate in Hz. */
    int audio_channels;
    unsigned long long filesize;        /* Exact size in bytes. */
    unsigned long long filesize_approx; /* Estimated size in bytes. */
    const char *format_note; /* Free text, e.g. "720p" or "DASH audio". */
    const char *language;    /* Language tag, e.g. "en". */

    /* Added in ABI 5. */
    const char *dynamic_range; /* "SDR", "HDR10", "HDR10+", "HDR12", "HLG" or "DV", as the adapter gave it. */
    int has_drm;               /* 1 if the stream is DRM-protected. MMRL never selects such formats. */
} mmrl_media;

typedef struct mmrl_result mmrl_result;

/* What a result is. Added in ABI 4. */
typedef enum mmrl_result_kind {
    MMRL_RESULT_VIDEO = 1,    /* One item with media candidates (audio-only items are "video" too, as in yt-dlp). */
    MMRL_RESULT_PLAYLIST = 2, /* A list of entries, possibly one page of many. */
    MMRL_RESULT_URL = 3,      /* A playlist entry that points to a page to discover. */
    /* A playlist entry the site lists with nothing in it, yt-dlp's None entry: it keeps its place in the
       numbering and has no fields. Added in ABI 29. */
    MMRL_RESULT_EMPTY = 4
} mmrl_result_kind;

/*
 * Finds media at target, which is either an absolute http(s) URL or a
 * search: an adapter's search prefix, an optional count and a query, as
 * yt-dlp writes them: "exsearch:cats" (first result), "exsearch10:cats"
 * (first 10) or "exsearchall:cats" (all of them). Either way the result is
 * the first page, with more to come through mmrl_discover_more; for a count,
 * the pages stop once they hold that many entries (since ABI 29; before, a
 * count came back complete in one result).
 *
 * When an adapter answers with a pointer to another page (for example an
 * embedded player), MMRL follows it, up to three times.
 *
 * An instance is not thread-safe: use one instance per thread, or serialize
 * calls.
 */
MMRL_API mmrl_status mmrl_discover(mmrl_instance *instance, const char *target, mmrl_result **out_result);

/*
 * Fetches the next page of a playlist whose mmrl_result_has_more is 1.
 * The new page is a separate playlist result with its own entries; free it
 * with mmrl_result_free. Added in ABI 4.
 */
MMRL_API mmrl_status mmrl_discover_more(mmrl_instance *instance, const mmrl_result *playlist, mmrl_result **out_next);

/*
 * Discovers a playlist entry of kind MMRL_RESULT_URL, as mmrl_discover does
 * its URL. An entry that is yt-dlp's url_transparent keeps its own fields over
 * what the page gives (its id too, unless it cuts a section), while the video
 * keeps its own webpage_url, as yt-dlp's process_ie_result merges them. Free
 * the result with mmrl_result_free. Added in ABI 27.
 */
MMRL_API mmrl_status mmrl_discover_entry(mmrl_instance *instance, const mmrl_result *entry, mmrl_result **out_result);

/* Frees a result from mmrl_discover, mmrl_discover_more or mmrl_discover_entry. Never pass a playlist entry. */
MMRL_API void mmrl_result_free(mmrl_result *result);

/* Added in ABI 4. */
MMRL_API mmrl_result_kind mmrl_result_get_kind(const mmrl_result *result);

/*
 * The adapter that produced the result, or "generic". For a URL entry, the
 * adapter that would handle its URL ("generic" when none lists the host
 * and generic discovery is on), or NULL.
 */
MMRL_API const char *mmrl_result_adapter(const mmrl_result *result);

/*
 * The target passed to mmrl_discover, for a top-level result (also when an
 * embed was followed: mmrl_result_string(r, "webpage_url") gives the page
 * the media came from). For a URL entry, the URL to discover. For a video
 * entry, its own page if the adapter gave one, else NULL.
 */
MMRL_API const char *mmrl_result_url(const mmrl_result *result);
/*
 * Added in ABI 32. For a URL entry whose adapter is known, the id that
 * adapter's URL patterns read from its URL (yt-dlp's get_temp_id), or NULL.
 * yt-dlp prints a flat entry with it when the entry gives no id.
 */
MMRL_API const char *mmrl_result_temp_id(const mmrl_result *result);
MMRL_API const char *mmrl_result_title(const mmrl_result *result);   /* May be NULL. */
MMRL_API size_t mmrl_result_media_count(const mmrl_result *result);
MMRL_API const mmrl_media *mmrl_result_media(const mmrl_result *result, size_t index); /* NULL if out of range. */

/*
 * Metadata, by yt-dlp field name. Added in ABI 4.
 *
 * mmrl_result_string returns a text field such as "id", "description",
 * "uploader", "channel_url", "upload_date" (YYYYMMDD), "live_status",
 * "webpage_url" or "extractor", or NULL when it is unknown or not text.
 * mmrl_result_number returns 1 and sets *out_value for a numeric field such
 * as "duration", "timestamp", "view_count" or "playlist_count", or returns
 * 0. Lists (tags, thumbnails, chapters, subtitles) are in mmrl_result_json.
 * The strings live as long as the result.
 */
MMRL_API const char *mmrl_result_string(const mmrl_result *result, const char *field);
MMRL_API int mmrl_result_number(const mmrl_result *result, const char *field, double *out_value);

/* Playlist entries. Each entry is a VIDEO or URL result owned by the playlist. Added in ABI 4. */
MMRL_API size_t mmrl_result_entry_count(const mmrl_result *result);
MMRL_API const mmrl_result *mmrl_result_entry(const mmrl_result *result, size_t index); /* NULL if out of range. */
MMRL_API int mmrl_result_has_more(const mmrl_result *result); /* 1 if mmrl_discover_more can fetch another page. */

/*
 * The result as JSON in the shape of yt-dlp's info dictionary, as
 * "yt-dlp -J" prints it, so tools that read yt-dlp's JSON can read MMRL's.
 * Valid as long as the result; NULL only when out of memory. Built on the
 * first call, so do not make that first call from two threads at once.
 * Added in ABI 4.
 */
MMRL_API const char *mmrl_result_json(const mmrl_result *result);

/*
 * Format selection. Added in ABI 5.
 *
 * Picks what to download from a video result the way yt-dlp's -f and -S
 * options do, with the same selector language and sort keys:
 *
 *   "bestvideo*+bestaudio/best"   (the default)
 *   "bv[height<=720]+ba/b"        best video up to 720p with the best audio
 *   "(mp4,webm)[height<480]"      two downloads: one mp4 and one webm
 *   "137+140", "ba[ext=m4a]/ba", "b.2", "all", "mergeall"
 *
 * format_sort takes yt-dlp's -S items, such as "res:720,+size,codec:h264".
 * Formats marked has_drm are never selected.
 *
 * With MMRL_SELECT_WRITE_SUBS or MMRL_SELECT_WRITE_AUTO_SUBS the subtitles
 * are chosen too, as yt-dlp's process_subtitles chooses them, and listed as
 * requested_subtitles in the selection's JSON; mmrl_download_selection
 * writes them.
 */
/* Messages as yt-dlp prints them (added in ABI 7, used by selection since ABI 8). */
typedef enum mmrl_log_level {
    MMRL_LOG_INFO = 0,    /* What yt-dlp prints, such as "[Merger] Merging formats into ...". */
    MMRL_LOG_WARNING = 1, /* What yt-dlp prints after "WARNING:". */
    MMRL_LOG_DEBUG = 2,   /* Command lines and program output, as yt-dlp's --verbose shows them. */
    MMRL_LOG_ERROR = 3    /* Added in ABI 10: what yt-dlp prints after "ERROR:" while the download goes on. */
} mmrl_log_level;

typedef void (*mmrl_log_fn)(void *user_data, mmrl_log_level level, const char *message);

/*
 * Cookies (ABI 18). Every instance keeps the cookies that servers set and
 * sends them back, as yt-dlp's cookiejar does: the Cookie header is added to
 * each request that has none, and is worked out again for each redirect.
 *
 * mmrl_load_cookies reads a Netscape format cookie file (yt-dlp's --cookies)
 * into the instance now, as YoutubeDLCookieJar.load does. A file that is
 * missing or cannot be opened is not an error: the cookies stay as they are,
 * as yt-dlp starts with an empty jar then. Lines it passes over go to log as
 * warnings ("skipping cookie file entry due to ..."). A file that is not a
 * cookie file gives MMRL_ERR_COOKIES, with yt-dlp's message in mmrl_last_error,
 * such as "'cookies.txt' does not look like a Netscape format cookies file".
 * With a NULL path it reads the file mmrl_set_cookie_file named, if that has
 * not been read yet.
 *
 * mmrl_set_cookie_file names a cookie file to read when the cookies are first
 * needed, as yt-dlp reads its cookie file: before the first request, before
 * mmrl_download_selection, and by mmrl_save_cookies. Its warnings go to log,
 * and so does yt-dlp's error (MMRL_LOG_ERROR), each time a read fails; the
 * call that needed the cookies then fails with MMRL_ERR_COOKIES, and the next
 * one tries again. Adapters cannot catch that failure.
 *
 * mmrl_save_cookies writes every cookie to path in the same format, as
 * YoutubeDLCookieJar.save does when yt-dlp closes: session cookies with an
 * expiry of 0, under a "# Netscape HTTP Cookie File" header.
 */
MMRL_API mmrl_status mmrl_load_cookies(mmrl_instance *instance, const char *path, mmrl_log_fn log, void *log_user_data);
MMRL_API mmrl_status mmrl_set_cookie_file(mmrl_instance *instance, const char *path, mmrl_log_fn log, void *log_user_data);
MMRL_API mmrl_status mmrl_save_cookies(mmrl_instance *instance, const char *path);

/*
 * Cookies from the user's own browser (ABI 21), as yt-dlp's
 * --cookies-from-browser BROWSER[+KEYRING][:PROFILE][::CONTAINER]. The
 * browser's cookie store is read when the cookies are first needed, like the
 * file mmrl_set_cookie_file names, and before that file, so the file's
 * cookies win over the browser's. browser is one of brave, chrome, chromium,
 * edge, firefox, opera, safari, vivaldi and whale (any case); this version
 * reads firefox and safari, and the others fail with "MMRL cannot read
 * cookies from X yet". profile is a profile name or, if it holds a path
 * separator, the path of a profile folder (Firefox) or cookie file (Safari);
 * NULL uses the browser's default places. keyring (BASICTEXT, GNOMEKEYRING,
 * KWALLET, KWALLET5 or KWALLET6) is for the Chromium browsers. container is
 * a Firefox container name, or "none" for cookies outside every container;
 * NULL reads them all. yt-dlp's messages go to log: "Extracting cookies from
 * firefox" and "Extracted N cookies from firefox" at MMRL_LOG_INFO, the
 * database path at MMRL_LOG_DEBUG, and a failed read at MMRL_LOG_ERROR, such
 * as "could not find firefox cookies database in [...]"; the call that
 * needed the cookies then fails with MMRL_ERR_COOKIES, and the next one
 * reads the browser again. Cookies are never sent anywhere but to the sites
 * that set them. Each call replaces the browser of the call before.
 */
MMRL_API mmrl_status mmrl_set_browser_cookies(mmrl_instance *instance, const char *browser, const char *profile,
                                              const char *keyring, const char *container, mmrl_log_fn log,
                                              void *log_user_data);

/*
 * Adapter messages (ABI 19). Adapters print what yt-dlp's extractors print
 * with mmrl.report ("[name] text" at MMRL_LOG_INFO), mmrl.warn
 * (MMRL_LOG_WARNING) and mmrl.debug (MMRL_LOG_DEBUG), and the sign-in
 * below prints yt-dlp's messages the same way. Without a log they are
 * dropped. log may be called during mmrl_initialize, mmrl_discover and
 * mmrl_discover_more.
 */
MMRL_API mmrl_status mmrl_set_log(mmrl_instance *instance, mmrl_log_fn log, void *log_user_data);

/*
 * Request headers (ABI 20), as yt-dlp's http_headers option (--add-header,
 * --user-agent, --referer, over yt-dlp's default headers). headers holds
 * count pairs: name, value, name, value, ... Each request the instance
 * makes (pages, manifests, media, subtitles and thumbnails) carries these
 * headers unless it sets the same header itself, and each format's
 * http_headers in the selection JSON starts from them, with the format's or
 * the video's own headers over them (YoutubeDL._calc_headers). Names are
 * kept in str.title() form ("x-api-key" becomes "X-Api-Key") and a later
 * name wins over an earlier one. A User-Agent is always there: the one in
 * headers, or else config.user_agent. Headers the transport sets itself
 * (Host, Content-Length, Connection and the like) and Cookie cannot be set;
 * cookies go in the instance's cookie jar. Each call replaces the headers of
 * the call before. At most 64 headers.
 */
MMRL_API mmrl_status mmrl_set_http_headers(mmrl_instance *instance, const char *const *headers, size_t count);

/*
 * Asks the person for a secret, such as a two-factor code, without showing
 * what they type (yt-dlp uses getpass). Write a NUL-terminated answer of at
 * most answer_size - 1 bytes and return MMRL_OK, or return any other status
 * to give up.
 */
typedef mmrl_status (*mmrl_prompt_fn)(void *user_data, const char *prompt, char *answer, size_t answer_size);

/*
 * Sign-ins (ABI 19), as yt-dlp's account options. Strings are copied; NULL
 * means not given.
 */
typedef struct mmrl_login_options {
    size_t struct_size;         /* Set by mmrl_login_options_init. */
    const char *username;       /* --username: used, with password, instead of any .netrc. */
    const char *password;       /* --password. */
    const char *twofactor;      /* --twofactor: the code mmrl.twofactor gives; NULL asks with prompt. */
    const char *video_password; /* --video-password: what mmrl.video_password gives. */
    int use_netrc;              /* --netrc: look the login up in a .netrc file. */
    const char *netrc_location; /* --netrc-location: a .netrc file, or the folder that holds one. NULL: the home
                                   folder (HOME, or USERPROFILE on Windows). Taken as it is: "~" is not expanded. */
    const char *netrc_command;  /* --netrc-cmd: a shell command that prints .netrc text; "{}" stands for the machine. */
    mmrl_prompt_fn prompt;      /* Asks for a two-factor code when twofactor is NULL. */
    void *prompt_user_data;
} mmrl_login_options;

MMRL_API void mmrl_login_options_init(mmrl_login_options *options);

/*
 * Sets the login for the adapters of instance. An adapter that lists a
 * netrc_machine and has a login function signs in the first time it is
 * used, as yt-dlp's InfoExtractor.initialize does: with username and
 * password when username is set, or else with the login netrc_command
 * prints or the .netrc file holds for its machine (yt-dlp's messages, such
 * as "No authenticators for <machine>", go to the log of mmrl_set_log).
 * A username given to an adapter that cannot sign in gives yt-dlp's warning
 * "Login with password is not supported for this website. ...". A sign-in
 * that fails makes that discovery fail; the next one tries again.
 * Adapters also read the login with mmrl.login_info, mmrl.twofactor and
 * mmrl.video_password (docs/lua-adapters.md).
 */
MMRL_API mmrl_status mmrl_set_login(mmrl_instance *instance, const mmrl_login_options *options);

/*
 * yt-dlp's cache (ABI 30): folder where adapters keep what they found
 * between runs, such as a site's client id or a sign-in token, as JSON
 * files (dir/<section>/<key>.json), with mmrl.cache_load and
 * mmrl.cache_store (docs/lua-adapters.md). dir is used as given: "~" and
 * variables are not expanded. NULL, the default, keeps no cache, as
 * yt-dlp's --no-cache-dir. The string is copied.
 */
MMRL_API mmrl_status mmrl_set_cache_dir(mmrl_instance *instance, const char *dir);

/*
 * yt-dlp's --rm-cache-dir: deletes the folder mmrl_set_cache_dir named and
 * everything in it. *existed (may be NULL) is set to 1 when the folder was
 * there and 0 when it was not. Fails with MMRL_ERR_INVALID_ARGUMENT, and
 * yt-dlp's message in mmrl_last_error, when no cache is set or when the
 * folder's name holds neither "cache" nor "tmp"; and with MMRL_ERR_IO when
 * the folder could not be deleted (*existed is then 1).
 */
MMRL_API mmrl_status mmrl_remove_cache(mmrl_instance *instance, int *existed);

/*
 * Signs in with the adapter for target now, if it has not yet, so that its
 * messages come before the caller's own, as yt-dlp's initialize runs before
 * "Extracting URL". mmrl_discover does the same for every adapter it uses.
 */
MMRL_API mmrl_status mmrl_initialize(mmrl_instance *instance, const char *target);

#define MMRL_SELECT_NO_MERGE 0x01u          /* No merging: the default becomes "best/bestvideo+bestaudio". */
#define MMRL_SELECT_PREFER_FREE 0x02u       /* --prefer-free-formats */
#define MMRL_SELECT_SORT_FORCE 0x04u        /* --format-sort-force */
#define MMRL_SELECT_VIDEO_MULTISTREAMS 0x08u /* --video-multistreams */
#define MMRL_SELECT_AUDIO_MULTISTREAMS 0x10u /* --audio-multistreams */
#define MMRL_SELECT_LIVE_FROM_START 0x20u    /* --live-from-start: live streams keep the merging default. */
#define MMRL_SELECT_WRITE_SUBS 0x40u         /* --write-subs (ABI 8) */
#define MMRL_SELECT_WRITE_AUTO_SUBS 0x80u    /* --write-auto-subs (ABI 8) */
#define MMRL_SELECT_ALL_SUBS 0x100u          /* --all-subs (ABI 8) */
/* --write-comments (ABI 8): ask the adapter's comments function, and keep the
   comments in the info JSON with comment_count, as yt-dlp's getcomments does. */
#define MMRL_SELECT_GET_COMMENTS 0x200u

/*
 * --parse-metadata and --replace-in-metadata (added in ABI 8). Each runs at
 * the stage its "WHEN:" prefix names, as yt-dlp runs them: pre_process
 * (the default) and after_filter while formats are selected, video and
 * before_dl while downloading, post_process, after_move and after_video in
 * mmrl_postprocess. Regexes are Python's, run with std::regex; lookbehind
 * and possessive quantifiers are refused.
 */
typedef struct mmrl_metadata_action {
    const char *parse;   /* --parse-metadata "[WHEN:]FROM:TO". NULL for a replacement. */
    const char *fields;  /* --replace-in-metadata "[WHEN:]FIELDS", fields separated by commas. */
    const char *regex;   /* --replace-in-metadata's REGEX. */
    const char *replace; /* --replace-in-metadata's REPLACE, with \1 or \g<name> for groups. */
} mmrl_metadata_action;

/* Added in ABI 11: which formats a test download (as --test makes it) checks before they are chosen. */
typedef enum mmrl_check_formats {
    MMRL_CHECK_FORMATS_DEFAULT = 0,  /* Only formats the site marked "__needs_testing". */
    MMRL_CHECK_FORMATS_SELECTED = 1, /* --check-formats: each format the selector would pick, until one works. */
    MMRL_CHECK_FORMATS_ALL = 2,      /* --check-all-formats: every format first; see mmrl_check_all_formats. */
    MMRL_CHECK_FORMATS_NONE = 3      /* --no-check-formats */
} mmrl_check_formats;

typedef struct mmrl_select_options {
    size_t struct_size;              /* Set by mmrl_select_options_init. */
    const char *format;              /* -f. NULL or "" for the default. */
    const char *format_sort;         /* -S. NULL or "" for yt-dlp's default order. */
    const char *merge_output_format; /* --merge-output-format, e.g. "mkv" or "mp4/mkv". NULL to choose. */
    unsigned int flags;              /* MMRL_SELECT_* */
    /* Added in ABI 8; options set up for ABI 5 to 7 leave them at their defaults. */
    const char *sub_langs;           /* --sub-langs: languages or regexes, "all", "-lang", separated by commas. NULL: English or the first. */
    const char *sub_format;          /* --sub-format, e.g. "srt" or "ass/srt/best". NULL: "best". */
    mmrl_log_fn log;                 /* May be NULL. */
    void *log_user_data;
    /* Kept with the selection, its downloads and their post-processing. A bad action: MMRL_ERR_INVALID_ARGUMENT. */
    const mmrl_metadata_action *metadata_actions;
    size_t metadata_action_count;
    /*
     * --sponsorblock-mark and --sponsorblock-remove values, each categories
     * separated by commas ("all", "default", "-filler", ...). Either one asks
     * the SponsorBlock API for YouTube videos while selecting and sets
     * "sponsorblock_chapters"; mmrl_postprocess marks or cuts them. The
     * caller adds MMRL_PP_EMBED_CHAPTERS for --sponsorblock-mark, as yt-dlp
     * does. A bad category: MMRL_ERR_INVALID_ARGUMENT.
     */
    const char *const *sponsorblock_mark;
    size_t sponsorblock_mark_count;
    const char *const *sponsorblock_remove;
    size_t sponsorblock_remove_count;
    const char *sponsorblock_api; /* --sponsorblock-api. NULL: "https://sponsor.ajay.app". */
    /*
     * Added in ABI 11. A format that fails its test is skipped: with a
     * warning "Unable to download format ID. Skipping...", or, for
     * MMRL_CHECK_FORMATS_ALL, an "[info]" line. The formats in the
     * selection's JSON say what their test found in "__working".
     */
    mmrl_check_formats check_formats;
    const char *check_formats_dir; /* Where test files go (yt-dlp's "temp" path). NULL or "": the system's temporary directory. */
} mmrl_select_options;

MMRL_API void mmrl_select_options_init(mmrl_select_options *options);

/*
 * yt-dlp's --check-all-formats for a video result: thumbnails that do not
 * answer a HEAD request and formats whose test download fails are left
 * out of the copy put in out_checked, with "[info]" lines to the options'
 * log, in yt-dlp's order (the best thumbnail until one works, every
 * format best first by the options' sort, then the other thumbnails).
 * Use the copy for listing and selecting; free it with mmrl_result_free.
 * Fails with MMRL_ERR_INVALID_ARGUMENT for a playlist or URL result.
 * Added in ABI 11.
 */
MMRL_API mmrl_status mmrl_check_all_formats(mmrl_instance *instance, const mmrl_result *result,
                                            const mmrl_select_options *options, mmrl_result **out_checked);

typedef struct mmrl_selection mmrl_selection;

/*
 * Selects formats from a video result. options may be NULL for the
 * defaults. Fails with MMRL_ERR_INVALID_ARGUMENT for a playlist or URL
 * result or a bad selector or sort item, and with MMRL_ERR_NO_FORMAT when
 * nothing matches. The selection does not point into the result.
 */
MMRL_API mmrl_status mmrl_select_formats(mmrl_instance *instance, const mmrl_result *result,
                                         const mmrl_select_options *options, mmrl_selection **out_selection);
MMRL_API void mmrl_selection_free(mmrl_selection *selection);

/* The downloads, in order. Each is one format or several to merge into one file. */
MMRL_API size_t mmrl_selection_count(const mmrl_selection *selection);
MMRL_API const char *mmrl_selection_format_id(const mmrl_selection *selection, size_t index); /* e.g. "137+140". */
MMRL_API const char *mmrl_selection_ext(const mmrl_selection *selection, size_t index);       /* The output container. */
MMRL_API size_t mmrl_selection_stream_count(const mmrl_selection *selection, size_t index);
MMRL_API const mmrl_media *mmrl_selection_stream(const mmrl_selection *selection, size_t index, size_t stream);

/* Every format, best first by the sort order in use (what "yt-dlp -F" lists, reversed). */
MMRL_API size_t mmrl_selection_sorted_count(const mmrl_selection *selection);
MMRL_API const mmrl_media *mmrl_selection_sorted(const mmrl_selection *selection, size_t index);

/*
 * Every format of a video result as a JSON array, worst first, with the
 * fields yt-dlp's sorter fills in: what "yt-dlp -F" lists. Of the options
 * only format_sort and the PREFER_FREE and SORT_FORCE flags count; options
 * may be NULL. An empty array means the video has no formats. Fails with
 * MMRL_ERR_INVALID_ARGUMENT for a playlist or URL result or a bad sort item.
 * Free the string with mmrl_free_string. Added in ABI 9.
 */
MMRL_API mmrl_status mmrl_sorted_formats_json(mmrl_instance *instance, const mmrl_result *result,
                                              const mmrl_select_options *options, char **out_json);

/*
 * The info dictionary as "yt-dlp -J -f ..." prints it: formats sorted worst
 * first, the selected format's fields at the top level, requested_formats
 * for a merge and requested_downloads. NULL only when out of memory.
 */
MMRL_API const char *mmrl_selection_json(const mmrl_selection *selection);

/* ---- Downloading (added in ABI 6) ---- */

#define MMRL_DOWNLOAD_NO_PART 0x01u              /* --no-part: write straight to the final name. */
#define MMRL_DOWNLOAD_NO_CONTINUE 0x02u          /* --no-continue: start partial files again. */
#define MMRL_DOWNLOAD_RESTRICT_FILENAMES 0x04u   /* --restrict-filenames */
#define MMRL_DOWNLOAD_WINDOWS_FILENAMES 0x08u    /* --windows-filenames (always on in Windows builds). */
#define MMRL_DOWNLOAD_NO_WINDOWS_FILENAMES 0x10u /* --no-windows-filenames */
#define MMRL_DOWNLOAD_FORCE_OVERWRITES 0x20u     /* --force-overwrites: download again even if the file exists. */
#define MMRL_DOWNLOAD_ABORT_ON_UNAVAILABLE_FRAGMENT 0x40u /* --abort-on-unavailable-fragments */
/* The files written beside a video (ABI 8). */
#define MMRL_DOWNLOAD_SKIP_DOWNLOAD 0x80u          /* --skip-download: write only the files below. */
#define MMRL_DOWNLOAD_WRITE_DESCRIPTION 0x100u     /* --write-description */
#define MMRL_DOWNLOAD_WRITE_INFO_JSON 0x200u       /* --write-info-json */
#define MMRL_DOWNLOAD_NO_CLEAN_INFO_JSON 0x400u    /* --no-clean-info-json: keep private and null fields. */
#define MMRL_DOWNLOAD_WRITE_THUMBNAIL 0x800u       /* --write-thumbnail */
#define MMRL_DOWNLOAD_WRITE_ALL_THUMBNAILS 0x1000u /* --write-all-thumbnails */
#define MMRL_DOWNLOAD_WRITE_URL_LINK 0x2000u       /* --write-url-link (.url) */
#define MMRL_DOWNLOAD_WRITE_WEBLOC_LINK 0x4000u    /* --write-webloc-link (.webloc) */
#define MMRL_DOWNLOAD_WRITE_DESKTOP_LINK 0x8000u   /* --write-desktop-link (.desktop) */
#define MMRL_DOWNLOAD_WRITE_LINK 0x10000u          /* --write-link: the kind this system uses. */
#define MMRL_DOWNLOAD_NO_OVERWRITES 0x20000u       /* --no-overwrites: keep files that are there. */
#define MMRL_DOWNLOAD_KEEP_VIDEO 0x40000u          /* -k: keep the subtitles and thumbnails that convert_* replaced. */
/* Added in ABI 10. */
#define MMRL_DOWNLOAD_UPDATE_TIME 0x80000u         /* --mtime: give files the time in the Last-Modified header. */
#define MMRL_DOWNLOAD_KEEP_FRAGMENTS 0x100000u     /* --keep-fragments: leave each fragment as NAME.part-FragN. */
#define MMRL_DOWNLOAD_TEST 0x200000u              /* --test: only the start of each file (10241 bytes), or its first fragment. Added in ABI 11. */

/*
 * Added in ABI 10: an mmrl_download_selection error that starts with this
 * is yt-dlp's last word on a request that failed every retry, such as
 * "[download] Got error: HTTP Error 503: Service Unavailable. Giving up after 10 retries".
 */
#define MMRL_DOWNLOAD_GOT_ERROR "[download] Got error: "


typedef enum mmrl_progress_status {
    MMRL_PROGRESS_DOWNLOADING = 0,
    MMRL_PROGRESS_FINISHED = 1,          /* One file is complete. */
    MMRL_PROGRESS_ALREADY_DOWNLOADED = 2, /* The file was there already, so nothing was fetched. */
    /*
     * Added in ABI 12: a fragmented download (HLS, DASH, Smooth Streaming)
     * names its file before opening it, as yt-dlp prints its Destination
     * line. No bytes have come yet. Older hosts can treat it as DOWNLOADING.
     */
    MMRL_PROGRESS_STARTED = 3
} mmrl_progress_status;

typedef struct mmrl_progress {
    size_t struct_size;
    mmrl_progress_status status;
    const char *filename;                    /* The file being written, under its final name. */
    size_t stream_index;                     /* Which stream of the download, from 0. */
    size_t stream_count;
    unsigned long long downloaded_bytes;     /* In the file so far, resumed bytes included. */
    unsigned long long total_bytes;          /* 0 when the server didn't say. */
    unsigned long long total_bytes_estimate; /* A guess for fragmented streams; 0 when there is none. */
    size_t fragment_index;                   /* Fragments done; both 0 for a plain HTTP download. */
    size_t fragment_count;                   /* 0 for a live stream that is still growing. */
    double elapsed;                          /* Seconds since this file started. */
    double speed;                            /* Bytes per second, or -1 when not known yet. */
    double eta;                              /* Seconds left, or -1 when not known. */
    /*
     * Added in ABI 16: 1 when ffmpeg does the download. downloaded_bytes is
     * then the part file's size so far, and yt-dlp shows no progress line
     * for it; the calls still let the host stop the download.
     */
    int external;
} mmrl_progress;

/* Called as a download goes, and once when each file finishes. Return nonzero to stop (MMRL_ERR_CANCELLED). */
typedef int (*mmrl_progress_fn)(void *user_data, const mmrl_progress *progress);

/* Added in ABI 16: one --downloader choice. */
typedef struct mmrl_downloader_choice {
    const char *protocol;   /* "default", "http", "ftp", "m3u8", "dash", "rtsp", "rtmp" or "mms" (yt-dlp's short names). */
    const char *downloader; /* "native", "ffmpeg", or the name or path of another external downloader (see below). */
} mmrl_downloader_choice;

/* Added in ABI 16: one --downloader-args entry, already split into arguments. */
typedef struct mmrl_downloader_args {
    const char *name; /* "ffmpeg", "ffmpeg_i1", "ffmpeg_i", "ffmpeg_o1", "ffmpeg_o", another downloader's name, or "default". */
    const char *const *args;
    size_t arg_count;
} mmrl_downloader_args;

typedef struct mmrl_download_options {
    size_t struct_size;                 /* Set by mmrl_download_options_init. */
    const char *output_template;        /* -o. NULL: "%(title)s [%(id)s].%(ext)s". */
    const char *output_dir;             /* -P. NULL: the current directory. */
    const char *na_placeholder;         /* --output-na-placeholder. NULL: "NA". */
    unsigned int flags;                 /* MMRL_DOWNLOAD_* */
    unsigned int retries;               /* -R. Default 10. */
    unsigned int fragment_retries;      /* --fragment-retries. Default 10. */
    unsigned long long rate_limit;      /* -r, bytes per second. 0: no limit. */
    unsigned long long http_chunk_size; /* --http-chunk-size, bytes. 0: one request. */
    unsigned long long min_filesize;    /* --min-filesize. 0: none. */
    unsigned long long max_filesize;    /* --max-filesize. 0: none. */
    unsigned long stall_timeout_ms;     /* Built-in transport: give up when no data comes for this long. Default 20000. */
    mmrl_progress_fn progress;          /* May be NULL. */
    void *progress_user_data;
    /* Added in ABI 8. */
    const char *const *output_templates; /* -o TYPE:TEMPLATE, such as "subtitle:subs/%(title)s.%(ext)s". */
    size_t output_template_count;
    const char *const *output_paths;     /* -P TYPE:PATH, such as "temp:/tmp/dl" or "thumbnail:art". Untyped: home. */
    size_t output_path_count;
    mmrl_log_fn log;                     /* Messages as yt-dlp prints them. May be NULL. */
    void *log_user_data;
    /*
     * Run with ffmpeg after the files above are written and before the
     * media, as yt-dlp runs them (also with MMRL_DOWNLOAD_SKIP_DOWNLOAD).
     */
    const char *convert_subs;            /* --convert-subs: "srt", "vtt", "ass" or "lrc". NULL or "none": no. */
    const char *convert_thumbnails;      /* --convert-thumbnails: "jpg", "png" or "webp", or a mapping like "webp>jpg/png". */
    const char *ffmpeg_location;         /* --ffmpeg-location, for the two above. NULL: search PATH. */
    const char *const *postprocessor_args; /* --postprocessor-args for the two above, each "NAME:ARGS" or "ARGS". */
    size_t postprocessor_args_count;
    /* Added in ABI 10. */
    unsigned int trim_file_name;         /* --trim-filenames: characters kept before the extension. 0: no limit. */
    double sleep_subtitles;              /* --sleep-subtitles: seconds to wait before downloading each subtitle. */
    mmrl_retry_sleep retry_sleep_http;     /* --retry-sleep http:EXPR */
    mmrl_retry_sleep retry_sleep_fragment; /* --retry-sleep fragment:EXPR */
    /*
     * Added in ABI 11. -N: how many fragments of an HLS, DASH or Smooth
     * Streaming download are fetched at once. 0 or 1: one at a time (the
     * default). With more, the instance's fetch callback is called from
     * several threads at once, and the log callback from more than one
     * thread, though never from two at the same time. The progress callback
     * is always called from the thread that started the download.
     */
    unsigned int concurrent_fragments;
    /*
     * Added in ABI 12. --file-access-retries: how many times opening or
     * renaming a file is tried again when the system refuses it
     * (EACCES or EINVAL, as when another program holds the file on Windows).
     * Default 3.
     */
    unsigned int file_access_retries;
    mmrl_retry_sleep retry_sleep_file_access; /* --retry-sleep file_access:EXPR */
    unsigned long long throttled_rate; /* --throttled-rate: bytes per second; 0 for none. A plain download that stays
                                          slower than this for 3 seconds stops with MMRL_ERR_THROTTLED, keeping its part file. */
    /*
     * Added in ABI 15. When a download's info has section_start or
     * section_end (yt-dlp's --download-sections), it is downloaded with
     * ffmpeg, as yt-dlp's FFmpegFD does: one ffmpeg run that cuts the
     * section and, for a format of several streams, merges them.
     */
    int hls_use_mpegts;          /* --hls-use-mpegts for an HLS stream: 1 yes, 0 no, -1 (the default) live streams only. */
    int ffmpeg_log_level;        /* 0: ffmpeg runs with -hide_banner; 1: also -loglevel quiet (-q); 2: -loglevel verbose (-v). */
    int force_keyframes_at_cuts; /* --force-keyframes-at-cuts: re-encode the section instead of copying the streams. */
    /*
     * Added in ABI 16. Which downloader takes each format, as yt-dlp's
     * get_suitable_downloader picks it: "native" for MMRL's own, "ffmpeg"
     * for one ffmpeg run (which also merges a format of several streams).
     * Live HLS and live DASH go to ffmpeg unless "native" is chosen for
     * them; when ffmpeg can't be found, MMRL downloads them itself with a
     * warning. Since ABI 17, "aria2c", "curl", "wget", "axel" and "httpie"
     * (or a path to one) download plain HTTP formats when the program is
     * installed, and are passed over, as yt-dlp passes over them, when not.
     */
    const mmrl_downloader_choice *downloaders;    /* --downloader */
    size_t downloader_count;
    const mmrl_downloader_args *downloader_args;  /* --downloader-args */
    size_t downloader_args_count;
    int hls_prefer_native; /* 1: --hls-prefer-native, 0: --hls-prefer-ffmpeg, -1 (the default): neither. */
    /*
     * Added in ABI 17, for the external downloaders, which are passed these
     * as yt-dlp passes them: 1 or 0 when --no-progress or --progress
     * (no_progress), or --mtime or --no-mtime (update_time), was given; -1
     * (the default) when neither was. MMRL's own downloader goes by the host's
     * progress callback and MMRL_DOWNLOAD_UPDATE_TIME.
     */
    int no_progress;
    int update_time;
} mmrl_download_options;

MMRL_API void mmrl_download_options_init(mmrl_download_options *options);

typedef struct mmrl_download mmrl_download;

/*
 * Downloads one entry of a selection (index < mmrl_selection_count) with
 * the instance's transport or fetch callback. HTTP, HLS (with AES-128),
 * DASH and Smooth Streaming formats are supported; DRM-protected formats
 * are refused with MMRL_ERR_UNSUPPORTED. Partial files (".part", with a
 * ".ytdl" state file for fragmented streams) are resumed on the next call.
 *
 * A download of several streams writes each one to its own file, named as
 * yt-dlp names them before merging ("Title [id].f137.mp4"); merging comes
 * with post-processing. options may be NULL for the defaults.
 *
 * Before the media, the files asked for with the MMRL_DOWNLOAD_WRITE_*
 * flags are written, in yt-dlp's order: the description, the subtitles
 * chosen with the MMRL_SELECT_*_SUBS flags, thumbnails, the info JSON and
 * internet shortcuts. Files that belong in another place ("temp:" or a
 * type's path) are moved there by mmrl_postprocess, as yt-dlp moves them
 * after post-processing; with MMRL_DOWNLOAD_SKIP_DOWNLOAD they are moved
 * at once and nothing else is downloaded.
 *
 * convert_subs and convert_thumbnails then convert those files with ffmpeg.
 * When one fails nothing more is downloaded: MMRL_ERR_POSTPROCESS, with
 * the message "Preprocessing: ..." as yt-dlp reports it.
 */
MMRL_API mmrl_status mmrl_download_selection(mmrl_instance *instance, const mmrl_selection *selection, size_t index,
                                             const mmrl_download_options *options, mmrl_download **out_download);
MMRL_API void mmrl_download_free(mmrl_download *download);

/*
 * yt-dlp's playlist files, written before a playlist's entries: the
 * playlist's info JSON, description and thumbnails, as the WRITE_INFO_JSON,
 * WRITE_DESCRIPTION, WRITE_THUMBNAIL and WRITE_ALL_THUMBNAILS flags of
 * options ask, named by its pl_infojson, pl_description and pl_thumbnail
 * output templates (and paths). playlist_json is the playlist's info as
 * JSON, as written; template_json the fields the templates see (NULL: the
 * same). Messages go to options' log. *out_info_json_written (may be NULL)
 * is set to 1 when the info JSON was written, not skipped or already there:
 * yt-dlp then writes it again once the entries are done, which this call
 * does with updated set to 1 (only the info JSON, always overwritten, as
 * the "updated playlist"). Added in ABI 9.
 */
MMRL_API mmrl_status mmrl_write_playlist_files(mmrl_instance *instance, const char *playlist_json, const char *template_json,
                                               const mmrl_download_options *options, int updated,
                                               int *out_info_json_written);

/* The file the download ends in. For several streams, the name the merged file will have. */
MMRL_API const char *mmrl_download_filename(const mmrl_download *download);
/* The files written (or found already there), one per stream. */
MMRL_API size_t mmrl_download_file_count(const mmrl_download *download);
MMRL_API const char *mmrl_download_file(const mmrl_download *download, size_t index); /* NULL if out of range. */
/* 1 when the streams still need merging into mmrl_download_filename. */
MMRL_API int mmrl_download_needs_merge(const mmrl_download *download);
/*
 * 1 when a file was given up on because its size is outside min_filesize or
 * max_filesize, as yt-dlp's downloader gives up on it: nothing is
 * post-processed. Added in ABI 11.
 */
MMRL_API int mmrl_download_aborted(const mmrl_download *download);
/*
 * The download's info dictionary as JSON, as yt-dlp's --print-json prints
 * it after the download (added in ABI 8). NULL only for a NULL download.
 */
MMRL_API const char *mmrl_download_info_json(const mmrl_download *download);

/*
 * The file name a download would get (yt-dlp's --print filename), without
 * downloading. Free the string with mmrl_free_string.
 */
MMRL_API mmrl_status mmrl_prepare_filename(mmrl_instance *instance, const mmrl_selection *selection, size_t index,
                                           const mmrl_download_options *options, char **out_filename);
MMRL_API void mmrl_free_string(char *string);

/* ---- Post-processing (added in ABI 7) ---- */

/* --fixup */
typedef enum mmrl_fixup_policy {
    MMRL_FIXUP_DETECT_OR_WARN = 0, /* The default: fix files that were just downloaded. */
    MMRL_FIXUP_NEVER = 1,
    MMRL_FIXUP_WARN = 2,           /* Only warn. */
    MMRL_FIXUP_FORCE = 3           /* Fix files that were already there too. */
} mmrl_fixup_policy;

#define MMRL_PP_EXTRACT_AUDIO 0x01u      /* -x, --extract-audio */
#define MMRL_PP_KEEP_VIDEO 0x02u         /* -k, --keep-video: keep the files a postprocessor replaced. */
#define MMRL_PP_NO_POST_OVERWRITES 0x04u /* --no-post-overwrites */
#define MMRL_PP_EMBED_METADATA 0x08u     /* --embed-metadata */
#define MMRL_PP_EMBED_CHAPTERS 0x10u     /* --embed-chapters */
/*
 * Added in ABI 8. Embedding needs the files: download with
 * MMRL_SELECT_WRITE_SUBS (or MMRL_SELECT_WRITE_AUTO_SUBS) and
 * MMRL_DOWNLOAD_WRITE_THUMBNAIL, as yt-dlp's --embed-subs and
 * --embed-thumbnail turn them on. The files are deleted once embedded
 * unless the KEEP flag says they were asked for too.
 */
#define MMRL_PP_EMBED_SUBS 0x20u         /* --embed-subs */
#define MMRL_PP_KEEP_SUBS 0x40u          /* --write-subs as well: keep the subtitle files. */
#define MMRL_PP_EMBED_THUMBNAIL 0x80u    /* --embed-thumbnail */
#define MMRL_PP_KEEP_THUMBNAIL 0x100u    /* --write-thumbnail as well: keep the thumbnail files. */
#define MMRL_PP_EMBED_INFO_JSON 0x200u   /* --embed-info-json: attach it to mkv/mka, writing it if needed. */
#define MMRL_PP_NO_EMBED_INFO_JSON 0x400u /* --no-embed-info-json. Neither flag: attach a written one with --embed-metadata. */
#define MMRL_PP_SPLIT_CHAPTERS 0x800u    /* --split-chapters: one file per chapter, named by the "chapter" output template. */
#define MMRL_PP_FORCE_KEYFRAMES_AT_CUTS 0x1000u /* --force-keyframes-at-cuts: re-encode so cuts and splits are exact. */
#define MMRL_PP_XATTRS 0x2000u           /* --xattrs: extended attributes on Linux and macOS, alternate streams on NTFS. */

typedef enum mmrl_pp_status {
    MMRL_PP_STARTED = 0,
    MMRL_PP_RUNNING = 1, /* Polled about ten times a second while ffmpeg or ffprobe runs. */
    MMRL_PP_FINISHED = 2
} mmrl_pp_status;

/* postprocessor is yt-dlp's name for it, such as "Merger" or "ExtractAudio". Return nonzero to stop (MMRL_ERR_CANCELLED). */
typedef int (*mmrl_pp_hook_fn)(void *user_data, const char *postprocessor, mmrl_pp_status status);

typedef struct mmrl_postprocess_options {
    size_t struct_size;                    /* Set by mmrl_postprocess_options_init. */
    const char *ffmpeg_location;           /* --ffmpeg-location: a directory or the program. NULL: search PATH. */
    unsigned int flags;                    /* MMRL_PP_* */
    mmrl_fixup_policy fixup;               /* --fixup */
    const char *audio_format;              /* --audio-format, with MMRL_PP_EXTRACT_AUDIO. NULL: "best". */
    const char *audio_quality;             /* --audio-quality: 0 (best) to 10 (worst), or a bitrate like "128K". NULL: "5". */
    const char *remux_video;               /* --remux-video, e.g. "mkv" or "webm>mkv/mp4". */
    const char *recode_video;              /* --recode-video */
    const char *const *postprocessor_args; /* --postprocessor-args values, each "NAME:ARGS" or "ARGS". */
    size_t postprocessor_args_count;
    mmrl_log_fn log;                       /* May be NULL. */
    void *log_user_data;
    mmrl_pp_hook_fn hook;                  /* May be NULL. */
    void *hook_user_data;
    /* Added in ABI 8. --remove-chapters values: a regex for chapter titles, or "*start-end" times. */
    const char *const *remove_chapters;
    size_t remove_chapters_count;
    const char *sponsorblock_chapter_title; /* --sponsorblock-chapter-title. NULL: "[SponsorBlock]: %(category_names)l". */
    /*
     * Added in ABI 12. --hls-use-mpegts: 1 when an HLS download is meant to stay
     * MPEG-TS, so it is not fixed up; 0 for --no-hls-use-mpegts; -1 (the
     * default) when neither was given, which also fixes up live streams.
     */
    int hls_use_mpegts;
} mmrl_postprocess_options;

MMRL_API void mmrl_postprocess_options_init(mmrl_postprocess_options *options);

/*
 * Runs yt-dlp's post-processing on a finished download, in yt-dlp's order:
 * merging several streams, the fixups the download needs, then audio
 * extraction, remuxing or recoding, embedded subtitles, metadata and the
 * embedded thumbnail. ffmpeg and ffprobe are run
 * as programs; MMRL does not link them. Afterwards mmrl_download_filename is
 * the final file, and mmrl_download_file lists it alone.
 */
MMRL_API mmrl_status mmrl_postprocess(mmrl_instance *instance, mmrl_download *download, const mmrl_postprocess_options *options);

/*
 * Added in ABI 9. --concat-playlist: yt-dlp's FFmpegConcat, run once a
 * playlist is done. playlist_json is the playlist with its entries as they
 * were downloaded: each entry's requested_downloads[0] has its filepath and
 * ext. With only_multi_video (the default policy, "multi_video"), only a
 * playlist whose _type is "multi_video" is joined. The joined file is named
 * by the "pl_video" output template of download_options, filled from the
 * playlist and its playlist_* fields; template_json (may be NULL) adds
 * fields the playlist lacks, such as epoch. One file is moved there; more
 * are joined with ffmpeg's concat demuxer and then deleted, unless
 * MMRL_PP_KEEP_VIDEO is set. On success *out_playlist_json (if not NULL)
 * is the playlist with requested_downloads set to the joined file; free it
 * with mmrl_free_string. Fails with MMRL_ERR_POSTPROCESS and yt-dlp's
 * message when the files can't be joined.
 */
MMRL_API mmrl_status mmrl_concat_playlist(mmrl_instance *instance, const char *playlist_json, const char *template_json,
                                          const mmrl_download_options *download_options,
                                          const mmrl_postprocess_options *options, int only_multi_video,
                                          char **out_playlist_json);


#ifdef __cplusplus
}
#endif
#endif
