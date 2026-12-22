/*
 * Discovery tests. Adapters and pages come from tests/fixtures; the fetch
 * callback serves local files, so no test touches the network.
 */
#include "mmrl/mmrl.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif

#ifndef MMRL_TEST_FIXTURES
#error "MMRL_TEST_FIXTURES must point at tests/fixtures"
#endif

static int failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

#define CHECK_STATUS(expr, expected)                                                     \
    do {                                                                                 \
        mmrl_status got_ = (expr);                                                       \
        if (got_ != (expected)) {                                                        \
            fprintf(stderr, "%s:%d: %s returned %s, expected %s\n", __FILE__, __LINE__, \
                    #expr, mmrl_status_string(got_), mmrl_status_string(expected));     \
            ++failures;                                                                  \
        }                                                                                \
    } while (0)

static int json_has(const mmrl_result *result, const char *needle);
static int str_eq(const char *a, const char *b) { return a && b && strcmp(a, b) == 0; }

static void fixture_path(char *out, size_t size, const char *relative) {
    snprintf(out, size, "%s/%s", MMRL_TEST_FIXTURES, relative);
}

static const char *content_type_for(const char *path) {
    static const struct {
        const char *ext;
        const char *type;
    } types[] = {
        {".html", "text/html; charset=utf-8"}, {".json", "application/json"},
        {".mp3", "audio/mpeg"}, {".m3u8", "application/vnd.apple.mpegurl"},
        {".mpd", "application/dash+xml"}, {".jpg", "image/jpeg"},
        {".mp4", "video/mp4"}, {".txt", "text/plain"},
    };
    size_t len = strlen(path);
    size_t i;
    for (i = 0; i < sizeof types / sizeof types[0]; ++i) {
        size_t n = strlen(types[i].ext);
        if (len >= n && strcmp(path + len - n, types[i].ext) == 0) return types[i].type;
    }
    return NULL;
}

/* Serves https://<host>/<path> from fixtures/pages/<host>/<path>[.html]. */
static mmrl_status serve_fixture(void *user_data, const char *url, mmrl_fetch_sink *sink) {
    int *calls = (int *)user_data;
    const char *rest = strstr(url, "://");
    char relative[1024];
    char path[2048];
    FILE *file;
    const char *last_slash;
    char buffer[4096];
    size_t n;

    if (calls) ++*calls;
    if (!rest) return MMRL_ERR_INVALID_ARGUMENT;
    rest += 3;
    snprintf(relative, sizeof relative, "pages/%s", rest);
    relative[strcspn(relative, "?#")] = '\0';
    last_slash = strrchr(relative, '/');
    if (last_slash && !strchr(last_slash, '.')) strncat(relative, ".html", sizeof relative - strlen(relative) - 1);
    fixture_path(path, sizeof path, relative);

    file = fopen(path, "rb");
    if (!file) {
        mmrl_fetch_sink_set_status(sink, 404);
        return MMRL_OK;
    }
    if (content_type_for(path)) mmrl_fetch_sink_add_header(sink, "Content-Type", content_type_for(path));
    while ((n = fread(buffer, 1, sizeof buffer, file)) > 0) {
        if (mmrl_fetch_sink_write(sink, buffer, n) != MMRL_OK) {
            fclose(file);
            return MMRL_ERR_LIMIT;
        }
    }
    fclose(file);
    return MMRL_OK;
}

static mmrl_instance *create(const char *adapters, mmrl_fetch_fn fetch, void *user_data, mmrl_config *overrides) {
    char dir[1024];
    mmrl_config config;
    mmrl_instance *instance = NULL;
    mmrl_status status;

    if (overrides) {
        config = *overrides;
    } else {
        mmrl_config_init(&config);
    }
    fixture_path(dir, sizeof dir, adapters);
    config.adapter_dir = dir;
    config.disable_builtin_transport = 1; /* These tests never touch the network. */
    config.fetch = fetch;
    config.fetch_user_data = user_data;
    status = mmrl_create(&config, &instance);
    if (status != MMRL_OK) {
        fprintf(stderr, "mmrl_create(%s) failed: %s: %s\n", adapters, mmrl_status_string(status), mmrl_last_create_error());
        ++failures;
    }
    return instance;
}

static void test_example_adapter(void) {
    int calls = 0;
    mmrl_config config;
    mmrl_instance *instance;
    mmrl_result *result = NULL;
    const mmrl_media *m;

    mmrl_config_init(&config);
    config.disable_generic = 1;
    instance = create("adapters/good", serve_fixture, &calls, &config);
    if (!instance) return;
    CHECK(mmrl_adapter_count(instance) == 1);
    CHECK(str_eq(mmrl_adapter_name(instance, 0), "example-video"));
    CHECK(mmrl_adapter_name(instance, 1) == NULL);

    CHECK_STATUS(mmrl_discover(instance, "HTTPS://Video.Example.com/watch/42#t=3", &result), MMRL_OK);
    if (!result) {
        fprintf(stderr, "  %s\n", mmrl_last_error(instance));
        mmrl_destroy(instance);
        return;
    }
    CHECK(calls == 2);
    CHECK(str_eq(mmrl_result_adapter(result), "example-video"));
    CHECK(str_eq(mmrl_result_url(result), "https://video.example.com/watch/42#t=3"));
    CHECK(str_eq(mmrl_result_title(result), "Sunrise over the test harbor & pier"));
    CHECK(mmrl_result_media_count(result) == 4);

    m = mmrl_result_media(result, 0);
    CHECK(m && m->kind == MMRL_MEDIA_VIDEO);
    CHECK(m && str_eq(m->url, "https://video.example.com/media/42/720.mp4?token=a&b=1"));
    CHECK(m && str_eq(m->format_id, "720p"));
    CHECK(m && str_eq(m->mime_type, "video/mp4"));
    CHECK(m && m->ext == NULL);
    CHECK(m && m->width == 1280 && m->height == 720);
    CHECK(m && str_eq(m->protocol, "http"));

    m = mmrl_result_media(result, 1);
    CHECK(m && str_eq(m->url, "https://cdn.video.example.com/media/42/360.webm"));
    CHECK(m && m->height == 360);

    m = mmrl_result_media(result, 2);
    CHECK(m && m->kind == MMRL_MEDIA_AUDIO);
    CHECK(m && str_eq(m->url, "https://video.example.com/media/42/audio.m4a"));
    CHECK(m && str_eq(m->format_id, "audio-128"));
    CHECK(m && str_eq(m->ext, "m4a"));
    CHECK(m && fabs(m->bitrate_kbps - 128.0) < 1e-9);

    m = mmrl_result_media(result, 3);
    CHECK(m && m->kind == MMRL_MEDIA_IMAGE);
    CHECK(m && str_eq(m->url, "https://video.example.com/thumbs/42.jpg"));
    CHECK(mmrl_result_media(result, 4) == NULL);
    mmrl_result_free(result);

    result = NULL;
    CHECK_STATUS(mmrl_discover(instance, "https://video.example.com/watch/404", &result), MMRL_ERR_NO_MEDIA);
    CHECK(result == NULL);
    CHECK_STATUS(mmrl_discover(instance, "https://video.example.com/about", &result), MMRL_ERR_NO_MEDIA);
    CHECK_STATUS(mmrl_discover(instance, "https://video.example.com/nothing", &result), MMRL_ERR_NOTHING);
    CHECK(result == NULL);
    CHECK(strncmp(mmrl_last_error(instance), "Extractor example-video returned nothing; please report this issue", 66) == 0);
    CHECK_STATUS(mmrl_discover(instance, "https://other.example.org/watch/42", &result), MMRL_ERR_UNSUPPORTED);
    CHECK(strstr(mmrl_last_error(instance), "other.example.org") != NULL);
    CHECK_STATUS(mmrl_discover(instance, "https://example.com/", &result), MMRL_ERR_UNSUPPORTED);
    CHECK_STATUS(mmrl_discover(instance, "ftp://video.example.com/watch/42", &result), MMRL_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(mmrl_discover(instance, "not a url", &result), MMRL_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(mmrl_discover(instance, "https://user:pw@video.example.com/watch/42", &result), MMRL_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(mmrl_discover(instance, NULL, &result), MMRL_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(mmrl_discover(NULL, "https://video.example.com/watch/42", &result), MMRL_ERR_INVALID_ARGUMENT);

    /* "*.video.example.com" matches subdomains (this page is missing, so no media) but not look-alikes. */
    CHECK_STATUS(mmrl_discover(instance, "https://www.video.example.com/watch/42", &result), MMRL_ERR_NO_MEDIA);
    CHECK_STATUS(mmrl_discover(instance, "https://evilvideo.example.com/watch/42", &result), MMRL_ERR_UNSUPPORTED);

    mmrl_destroy(instance);
}

static void test_without_fetch_callback(void) {
    mmrl_instance *instance = create("adapters/good", NULL, NULL, NULL);
    mmrl_result *result = NULL;
    if (!instance) return;
    CHECK_STATUS(mmrl_discover(instance, "https://video.example.com/watch/42", &result), MMRL_ERR_FETCH);
    CHECK(strstr(mmrl_last_error(instance), "no fetch callback") != NULL);
    /* Generic discovery needs a way to fetch, so unknown hosts stay unsupported. */
    CHECK_STATUS(mmrl_discover(instance, "https://generic.example/tags", &result), MMRL_ERR_UNSUPPORTED);
    mmrl_destroy(instance);
}

static mmrl_status echo_fetch(void *user_data, const char *url, mmrl_fetch_sink *sink) {
    char text[4096];
    size_t i, count = mmrl_fetch_sink_request_header_count(sink);
    size_t body_size = 0;
    const char *body = (const char *)mmrl_fetch_sink_request_body(sink, &body_size);
    mmrl_status status;
    (void)user_data;

    if (strstr(url, "/missing")) {
        mmrl_fetch_sink_set_status(sink, 404);
        return MMRL_OK;
    }
    snprintf(text, sizeof text, "%s\n", mmrl_fetch_sink_method(sink));
    for (i = 0; i < count; ++i) {
        size_t used = strlen(text);
        snprintf(text + used, sizeof text - used, "%s: %s\n", mmrl_fetch_sink_request_header_name(sink, i),
                 mmrl_fetch_sink_request_header_value(sink, i));
    }
    strncat(text, "\n", sizeof text - strlen(text) - 1);
    CHECK(mmrl_fetch_sink_request_header_name(sink, count) == NULL);
    CHECK(mmrl_fetch_sink_add_header(sink, "Content-Type", "Text/HTML; charset=utf-8") == MMRL_OK);
    CHECK(mmrl_fetch_sink_add_header(sink, "X-Multi", "a") == MMRL_OK);
    CHECK(mmrl_fetch_sink_add_header(sink, "x-multi", " b ") == MMRL_OK);
    CHECK(mmrl_fetch_sink_add_header(sink, "Bad Name", "1") == MMRL_ERR_INVALID_ARGUMENT);
    CHECK(mmrl_fetch_sink_add_header(sink, "X-Bad", "1\r\nX-Injected: 1") == MMRL_ERR_INVALID_ARGUMENT);
    status = mmrl_fetch_sink_write(sink, text, strlen(text));
    if (status == MMRL_OK && body) status = mmrl_fetch_sink_write(sink, body, body_size);
    return status;
}

static void test_request_options(void) {
    mmrl_instance *instance = create("adapters/requests", echo_fetch, NULL, NULL);
    mmrl_result *result = NULL;
    if (!instance) return;
    CHECK_STATUS(mmrl_discover(instance, "https://requests.example.com/", &result), MMRL_OK);
    if (!result) {
        fprintf(stderr, "  %s\n", mmrl_last_error(instance));
    } else {
        CHECK(mmrl_result_media_count(result) == 5);
        CHECK(str_eq(mmrl_result_media(result, 0)->protocol, "hls"));
        CHECK(str_eq(mmrl_result_media(result, 1)->protocol, "dash"));
        CHECK(str_eq(mmrl_result_media(result, 2)->protocol, "dash"));
        CHECK(str_eq(mmrl_result_media(result, 3)->protocol, "hls"));
        CHECK(str_eq(mmrl_result_media(result, 4)->protocol, "http"));
    }
    mmrl_result_free(result);
    mmrl_destroy(instance);
}

/* Runs generic discovery on a fixture page and checks the title and media count. */
static mmrl_result *generic(mmrl_instance *instance, const char *url, const char *title, size_t count) {
    mmrl_result *result = NULL;
    CHECK_STATUS(mmrl_discover(instance, url, &result), MMRL_OK);
    if (!result) {
        fprintf(stderr, "  %s: %s\n", url, mmrl_last_error(instance));
        return NULL;
    }
    CHECK(str_eq(mmrl_result_adapter(result), "generic"));
    if (title) {
        CHECK(str_eq(mmrl_result_title(result), title));
    } else {
        CHECK(mmrl_result_title(result) == NULL);
    }
    CHECK(mmrl_result_media_count(result) == count);
    if (mmrl_result_media_count(result) != count) {
        size_t i;
        for (i = 0; i < mmrl_result_media_count(result); ++i) fprintf(stderr, "  got %s\n", mmrl_result_media(result, i)->url);
    }
    return result;
}

static int media_is(const mmrl_result *result, size_t index, mmrl_media_kind kind, const char *url, const char *protocol,
                    const char *ext, const char *mime_type, int width, int height) {
    const mmrl_media *m = mmrl_result_media(result, index);
    int ok = m && m->kind == kind && str_eq(m->url, url) && str_eq(m->protocol, protocol) &&
             (ext ? str_eq(m->ext, ext) : m->ext == NULL) &&
             (mime_type ? str_eq(m->mime_type, mime_type) : m->mime_type == NULL) && m->width == width &&
             m->height == height;
    if (!ok && m) {
        fprintf(stderr, "  media %u: kind %d url %s protocol %s ext %s mime %s %dx%d\n", (unsigned)index, (int)m->kind,
                m->url, m->protocol, m->ext ? m->ext : "(null)", m->mime_type ? m->mime_type : "(null)", m->width, m->height);
    }
    return ok;
}

static void test_generic(void) {
    mmrl_instance *instance = create("adapters/good", serve_fixture, NULL, NULL);
    mmrl_result *r;
    if (!instance) return;

    r = generic(instance, "https://generic.example/tags", "Tags & Things", 3);
    if (r) {
        CHECK(media_is(r, 0, MMRL_MEDIA_VIDEO, "https://generic.example/media/clip.mp4", "http", "mp4", "video/mp4", 640, 360));
        CHECK(media_is(r, 1, MMRL_MEDIA_VIDEO, "https://generic.example/clip.webm", "http", "webm", "video/webm", 640, 360));
        CHECK(media_is(r, 2, MMRL_MEDIA_AUDIO, "https://generic.example/sound.mp3", "http", "mp3", NULL, 0, 0));
        /* Numbered by place in yt-dlp's default order, worst first: the audio, the webm, the mp4. */
        CHECK(str_eq(mmrl_result_media(r, 0)->format_id, "2"));
        CHECK(str_eq(mmrl_result_media(r, 1)->format_id, "1"));
        CHECK(str_eq(mmrl_result_media(r, 2)->format_id, "0"));
    }
    mmrl_result_free(r);

    r = generic(instance, "https://generic.example/meta", "Open Graph \"clip\"", 3);
    if (r) {
        CHECK(media_is(r, 0, MMRL_MEDIA_VIDEO, "https://cdn.generic.example/v/1.mp4", "http", "mp4", "video/mp4", 1920, 1080));
        CHECK(media_is(r, 1, MMRL_MEDIA_AUDIO, "https://cdn.generic.example/a/1", "http", NULL, NULL, 0, 0));
        CHECK(media_is(r, 2, MMRL_MEDIA_VIDEO, "https://generic.example/stream.m3u8", "hls", "m3u8", "application/x-mpegurl", 0, 0));
    }
    mmrl_result_free(r);

    r = generic(instance, "https://generic.example/player", "Player page", 1);
    if (r) CHECK(media_is(r, 0, MMRL_MEDIA_VIDEO, "https://generic.example/files/1.webm", "http", "webm", NULL, 0, 0));
    mmrl_result_free(r);

    r = generic(instance, "https://generic.example/jsonld", "LD page", 2);
    if (r) {
        CHECK(media_is(r, 0, MMRL_MEDIA_VIDEO, "https://generic.example/ld/clip.mp4", "http", "mp4", "video/mp4", 854, 480));
        CHECK(media_is(r, 1, MMRL_MEDIA_AUDIO, "https://generic.example/ld/track.ogg", "http", "ogg", NULL, 0, 0));
    }
    mmrl_result_free(r);

    r = generic(instance, "https://generic.example/base", NULL, 1);
    if (r) CHECK(media_is(r, 0, MMRL_MEDIA_VIDEO, "https://static.generic.example/assets/v.webm", "http", "webm", NULL, 0, 0));
    mmrl_result_free(r);

    r = generic(instance, "https://generic.example/media/song.mp3", "song", 1);
    if (r) CHECK(media_is(r, 0, MMRL_MEDIA_AUDIO, "https://generic.example/media/song.mp3", "http", "mp3", "audio/mpeg", 0, 0));
    mmrl_result_free(r);

    r = generic(instance, "https://generic.example/media/list.m3u8", "list", 1);
    if (r) {
        CHECK(media_is(r, 0, MMRL_MEDIA_VIDEO, "https://generic.example/media/list.m3u8", "hls", "m3u8",
                       "application/vnd.apple.mpegurl", 0, 0));
    }
    mmrl_result_free(r);

    r = generic(instance, "https://generic.example/media/manifest.mpd", "manifest", 1);
    if (r) CHECK(str_eq(mmrl_result_media(r, 0)->protocol, "dash"));
    mmrl_result_free(r);

    r = generic(instance, "https://generic.example/media/photo.jpg", "photo", 1);
    if (r) CHECK(mmrl_result_media(r, 0)->kind == MMRL_MEDIA_IMAGE);
    mmrl_result_free(r);

    r = NULL;
    CHECK_STATUS(mmrl_discover(instance, "https://generic.example/nothing", &r), MMRL_ERR_UNSUPPORTED);
    CHECK(strstr(mmrl_last_error(instance), "generic discovery found no media") != NULL);
    CHECK_STATUS(mmrl_discover(instance, "https://generic.example/media/notes.txt", &r), MMRL_ERR_UNSUPPORTED);
    CHECK_STATUS(mmrl_discover(instance, "https://generic.example/missing", &r), MMRL_ERR_FETCH);
    CHECK(strstr(mmrl_last_error(instance), "missing: Unable to download webpage: HTTP Error 404: Not Found") != NULL);
    CHECK(r == NULL);

    /* Hosts an adapter lists still go to that adapter. */
    CHECK_STATUS(mmrl_discover(instance, "https://video.example.com/watch/42", &r), MMRL_OK);
    CHECK(r && str_eq(mmrl_result_adapter(r), "example-video"));
    mmrl_result_free(r);
    mmrl_destroy(instance);
}

/* file: URLs with enable_file_urls, and data: URLs always: read without the fetch callback. */
static void test_local_urls(void) {
    char path[1024], url[1200];
    mmrl_config config;
    mmrl_instance *instance;
    mmrl_result *r = NULL;
    const mmrl_media *m;

    fixture_path(path, sizeof path, "local/clip.mp4");
    snprintf(url, sizeof url, "file://%s%s", path[0] == '/' ? "" : "/", path);

    instance = create("adapters/good", serve_fixture, NULL, NULL);
    if (instance) {
        CHECK_STATUS(mmrl_discover(instance, url, &r), MMRL_ERR_FETCH);
        CHECK(strstr(mmrl_last_error(instance), "file:// URLs are disabled by default") != NULL);
        mmrl_result_free(r);
        r = generic(instance, "data:video/mp4;base64,AAAA", "mp4;base64,AAAA", 1);
        if (r) {
            CHECK(media_is(r, 0, MMRL_MEDIA_VIDEO, "data:video/mp4;base64,AAAA", "http", NULL, "video/mp4", 0, 0));
            CHECK(json_has(r, "\"protocol\": \"data\""));
            mmrl_result_free(r);
        }
        mmrl_destroy(instance);
    }

    mmrl_config_init(&config);
    config.enable_file_urls = 1;
    instance = create("adapters/good", serve_fixture, NULL, &config);
    if (!instance) return;
    r = generic(instance, url, "clip", 1);
    if (r) {
        m = mmrl_result_media(r, 0);
        CHECK(m && str_eq(m->url, url) && str_eq(m->ext, "mp4") && str_eq(m->mime_type, "video/mp4"));
        CHECK(json_has(r, "\"webpage_url_domain\": null") && json_has(r, "\"protocol\": \"file\""));
        mmrl_result_free(r);
    }
    /* "file:/path" is the same file. */
    snprintf(url, sizeof url, "file:%s%s", path[0] == '/' ? "" : "/", path);
    r = generic(instance, url, "clip", 1);
    mmrl_result_free(r);
    r = NULL;
    snprintf(url, sizeof url, "file://otherhost%s%s", path[0] == '/' ? "" : "/", path);
    CHECK_STATUS(mmrl_discover(instance, url, &r), MMRL_ERR_FETCH);
    CHECK(strstr(mmrl_last_error(instance), "file not on local host") != NULL);
    mmrl_result_free(r);
    mmrl_destroy(instance);
}

static void test_manifests(void) {
    mmrl_instance *instance = create("adapters/manifests", serve_fixture, NULL, NULL);
    mmrl_result *r = NULL;
    const char *json;
    if (!instance) return;

    /* A master playlist straight from a link: its variants, its audio group and its subtitles. */
    r = generic(instance, "https://generic.example/media/master.m3u8", "master", 3);
    if (r) {
        CHECK(str_eq(mmrl_result_media(r, 0)->format_id, "hls-aud-Main"));
        CHECK(mmrl_result_media(r, 0)->kind == MMRL_MEDIA_AUDIO);
        CHECK(media_is(r, 1, MMRL_MEDIA_VIDEO, "https://generic.example/media/hls/720.m3u8", "hls", "mp4", NULL, 1280, 720));
        CHECK(str_eq(mmrl_result_media(r, 1)->format_id, "hls-1280"));
        CHECK(str_eq(mmrl_result_media(r, 1)->acodec, "none"));
        json = mmrl_result_json(r);
        CHECK(json_has(r, "\"manifest_url\": \"https://generic.example/media/master.m3u8\""));
        CHECK(json_has(r, "\"subtitles\": {\"en\": [{\"ext\": \"vtt\", \"protocol\": \"m3u8_native\", \"url\": \"https://generic.example/media/hls/subs-en.m3u8\"}]}"));
        if (!json_has(r, "\"subtitles\"")) fprintf(stderr, "  %s\n", json);
    }
    mmrl_result_free(r);

    /* A page that links a master playlist gets the playlist's formats. */
    r = generic(instance, "https://generic.example/hls-page", "HLS page", 3);
    if (r) CHECK(str_eq(mmrl_result_media(r, 2)->format_id, "hls-640"));
    mmrl_result_free(r);

    /* A DASH manifest: segment templates become fragment lists. */
    r = generic(instance, "https://generic.example/media/dash/stream.mpd", "stream", 2);
    if (r) {
        CHECK(media_is(r, 0, MMRL_MEDIA_VIDEO, "https://generic.example/media/dash/stream.mpd", "dash", "mp4", NULL, 1280, 720));
        CHECK(media_is(r, 1, MMRL_MEDIA_AUDIO, "https://generic.example/media/dash/stream.mpd", "dash", "m4a", NULL, 0, 0));
        CHECK(json_has(r, "\"fragment_base_url\": \"https://generic.example/media/dash/\""));
        CHECK(json_has(r, "\"fragments\": [{\"path\": \"v-v1-init.mp4\"}, {\"path\": \"v-v1-1.m4s\", \"duration\": 4.0}, {\"path\": \"v-v1-2.m4s\", \"duration\": 4.0}]"));
        if (!json_has(r, "v-v1-2.m4s")) fprintf(stderr, "  %s\n", mmrl_result_json(r));
    }
    mmrl_result_free(r);

    /* Smooth Streaming, through an adapter. */
    r = NULL;
    CHECK_STATUS(mmrl_discover(instance, "https://stream.example/ism", &r), MMRL_OK);
    if (r) {
        CHECK(mmrl_result_media_count(r) == 1);
        CHECK(str_eq(mmrl_result_media(r, 0)->protocol, "ism"));
        CHECK(str_eq(mmrl_result_media(r, 0)->format_id, "mss-video-1000"));
        CHECK(json_has(r, "\"protocol\": \"ism\""));
        CHECK(json_has(r, "QualityLevels(1000000)/Fragments(video=20000000)"));
        if (!json_has(r, "QualityLevels")) fprintf(stderr, "  %s\n", mmrl_result_json(r));
    }
    mmrl_result_free(r);

    /* A live DASH manifest keeps its format unless ignore_dynamic_mpd is set. */
    r = NULL;
    CHECK_STATUS(mmrl_discover(instance, "https://stream.example/live", &r), MMRL_OK);
    if (r) CHECK(json_has(r, "\"title\": \"Live 1\"") && mmrl_result_media_count(r) == 1);
    mmrl_result_free(r);
    {
        mmrl_config config;
        mmrl_instance *ignoring;
        mmrl_config_init(&config);
        CHECK(config.ignore_dynamic_mpd == 0);
        config.ignore_dynamic_mpd = 1;
        ignoring = create("adapters/manifests", serve_fixture, NULL, &config);
        if (ignoring) {
            r = NULL;
            CHECK_STATUS(mmrl_discover(ignoring, "https://stream.example/live", &r), MMRL_ERR_NO_MEDIA);
            CHECK(r == NULL);
            mmrl_destroy(ignoring);
        }
        /* With keep_videos_without_media the video is still a result, with no media. */
        CHECK(config.keep_videos_without_media == 0);
        config.keep_videos_without_media = 1;
        ignoring = create("adapters/manifests", serve_fixture, NULL, &config);
        if (ignoring) {
            r = NULL;
            CHECK_STATUS(mmrl_discover(ignoring, "https://stream.example/live", &r), MMRL_OK);
            if (r) {
                CHECK(mmrl_result_get_kind(r) == MMRL_RESULT_VIDEO);
                CHECK(mmrl_result_media_count(r) == 0);
                CHECK(json_has(r, "\"title\": \"Live 0\""));
            }
            mmrl_result_free(r);
            mmrl_destroy(ignoring);
        }
    }

    /* A fragment list written by the adapter. */
    r = NULL;
    CHECK_STATUS(mmrl_discover(instance, "https://stream.example/list", &r), MMRL_OK);
    if (r) CHECK(json_has(r, "{\"url\": \"https://cdn.stream.example/2.m4s\", \"duration\": 2.0}"));
    mmrl_result_free(r);

    r = NULL;
    CHECK_STATUS(mmrl_discover(instance, "https://stream.example/bad-token", &r), MMRL_ERR_INVALID_RESULT);
    CHECK(strstr(mmrl_last_error(instance), "not a fragment list from this discovery") != NULL);
    CHECK_STATUS(mmrl_discover(instance, "https://stream.example/bad-ism", &r), MMRL_ERR_INVALID_RESULT);
    CHECK_STATUS(mmrl_discover(instance, "https://stream.example/bad-path", &r), MMRL_ERR_INVALID_RESULT);
    CHECK(strstr(mmrl_last_error(instance), "fragment_base_url") != NULL);
    CHECK_STATUS(mmrl_discover(instance, "https://stream.example/parse-error", &r), MMRL_ERR_NO_MEDIA);
    CHECK(r == NULL);
    mmrl_destroy(instance);
}

static void test_sandbox(void) {
    mmrl_instance *instance = create("adapters/sandbox", serve_fixture, NULL, NULL);
    mmrl_result *result = NULL;
    if (!instance) return;
    CHECK_STATUS(mmrl_discover(instance, "https://sandbox.example.com/", &result), MMRL_OK);
    if (!result) fprintf(stderr, "  %s\n", mmrl_last_error(instance));
    mmrl_result_free(result);
    result = NULL;
    CHECK_STATUS(mmrl_discover(instance, "https://helpers.example.com/", &result), MMRL_OK);
    if (!result) fprintf(stderr, "  %s\n", mmrl_last_error(instance));
    mmrl_result_free(result);
    result = NULL;
    CHECK_STATUS(mmrl_discover(instance, "https://regex.example.com/", &result), MMRL_OK);
    if (!result) fprintf(stderr, "  %s\n", mmrl_last_error(instance));
    mmrl_result_free(result);
    result = NULL;
    CHECK_STATUS(mmrl_discover(instance, "https://pagehelpers.example.com/", &result), MMRL_OK);
    if (!result) fprintf(stderr, "  %s\n", mmrl_last_error(instance));
    mmrl_result_free(result);
    result = NULL;
    CHECK_STATUS(mmrl_discover(instance, "https://elements.example.com/", &result), MMRL_OK);
    if (!result) fprintf(stderr, "  %s\n", mmrl_last_error(instance));
    mmrl_result_free(result);
    result = NULL;
    CHECK_STATUS(mmrl_discover(instance, "https://urls.example.com/", &result), MMRL_OK);
    if (!result) fprintf(stderr, "  %s\n", mmrl_last_error(instance));
    mmrl_result_free(result);
    mmrl_destroy(instance);
}

static void test_limits_and_bad_results(void) {
    int calls = 0;
    mmrl_config config;
    mmrl_instance *instance;
    mmrl_result *result = NULL;

    mmrl_config_init(&config);
    config.adapter_memory_limit = 8u * 1024u * 1024u;
    config.adapter_instruction_limit = 5000;
    config.max_fetches = 5;
    instance = create("adapters/limits", serve_fixture, &calls, &config);
    if (!instance) return;
    CHECK(mmrl_adapter_count(instance) == 6);

    CHECK_STATUS(mmrl_discover(instance, "https://spin.example.com/", &result), MMRL_ERR_LIMIT);
    CHECK(strstr(mmrl_last_error(instance), "instruction") != NULL);
    CHECK_STATUS(mmrl_discover(instance, "https://hog.example.com/", &result), MMRL_ERR_LIMIT);
    CHECK(strstr(mmrl_last_error(instance), "memory") != NULL);
    CHECK_STATUS(mmrl_discover(instance, "https://loop.example.com/", &result), MMRL_ERR_LIMIT);
    CHECK(calls == 5);
    CHECK_STATUS(mmrl_discover(instance, "https://bad-url.example.com/", &result), MMRL_ERR_INVALID_RESULT);
    /* Two formats with one id are told apart as yt-dlp does: <id>-0 and <id>-1, worst first. */
    CHECK_STATUS(mmrl_discover(instance, "https://dup.example.com/", &result), MMRL_OK);
    if (result) {
        CHECK(mmrl_result_media_count(result) == 2);
        if (mmrl_result_media_count(result) == 2) {
            CHECK(strcmp(mmrl_result_media(result, 0)->format_id, "same-1") == 0 ||
                  strcmp(mmrl_result_media(result, 0)->format_id, "same-0") == 0);
            CHECK(strcmp(mmrl_result_media(result, 0)->format_id, mmrl_result_media(result, 1)->format_id) != 0);
        }
        mmrl_result_free(result);
        result = NULL;
    }
    CHECK_STATUS(mmrl_discover(instance, "https://fails.example.com/", &result), MMRL_ERR_ADAPTER);
    CHECK(strstr(mmrl_last_error(instance), "the site changed its layout") != NULL);

    /* An adapter that hit a limit can run again. */
    CHECK_STATUS(mmrl_discover(instance, "https://spin.example.com/", &result), MMRL_ERR_LIMIT);
    CHECK_STATUS(mmrl_discover(instance, "https://hog.example.com/", &result), MMRL_ERR_LIMIT);
    CHECK(result == NULL);
    mmrl_destroy(instance);
}

static void test_response_size_limit(void) {
    mmrl_config config;
    mmrl_instance *instance;
    mmrl_result *result = NULL;

    mmrl_config_init(&config);
    config.max_response_bytes = 64;
    instance = create("adapters/good", serve_fixture, NULL, &config);
    if (!instance) return;
    CHECK_STATUS(mmrl_discover(instance, "https://video.example.com/watch/42", &result), MMRL_ERR_LIMIT);
    mmrl_destroy(instance);
}

static void expect_create_failure(const char *adapters, mmrl_status expected) {
    char dir[1024];
    mmrl_config config;
    mmrl_instance *instance = (mmrl_instance *)&config; /* Must be reset to NULL. */

    mmrl_config_init(&config);
    fixture_path(dir, sizeof dir, adapters);
    config.adapter_dir = dir;
    CHECK_STATUS(mmrl_create(&config, &instance), expected);
    CHECK(instance == NULL);
    CHECK(mmrl_last_create_error()[0] != '\0');
}

static void test_create_failures(void) {
    mmrl_config config;
    mmrl_instance *instance = NULL;

    expect_create_failure("adapters/broken-syntax", MMRL_ERR_ADAPTER);
    CHECK(strstr(mmrl_last_create_error(), "broken.lua") != NULL);
    expect_create_failure("adapters/duplicate-name", MMRL_ERR_ADAPTER);
    CHECK(strstr(mmrl_last_create_error(), "same-name") != NULL);
    expect_create_failure("adapters/bad-hosts", MMRL_ERR_ADAPTER);
    expect_create_failure("adapters/does-not-exist", MMRL_ERR_IO);
    expect_create_failure("adapters/reserved-name", MMRL_ERR_ADAPTER);
    CHECK(strstr(mmrl_last_create_error(), "reserved") != NULL);
    expect_create_failure("adapters/bad-netrc-machine", MMRL_ERR_ADAPTER);
    CHECK(strstr(mmrl_last_create_error(), "netrc_machine") != NULL);
    expect_create_failure("adapters/login-without-machine", MMRL_ERR_ADAPTER);
    CHECK(strstr(mmrl_last_create_error(), "netrc_machine") != NULL);

    mmrl_config_init(&config);
    config.adapter_dir = "relative/adapters";
    CHECK_STATUS(mmrl_create(&config, &instance), MMRL_ERR_INVALID_ARGUMENT);
    config.adapter_dir = NULL;
    CHECK_STATUS(mmrl_create(&config, &instance), MMRL_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(mmrl_create(NULL, &instance), MMRL_ERR_INVALID_ARGUMENT);
    config.struct_size = 0;
    CHECK_STATUS(mmrl_create(&config, &instance), MMRL_ERR_INVALID_ARGUMENT);
    mmrl_config_init(&config);
    config.adapter_dir = MMRL_TEST_FIXTURES "/adapters/good";
    config.user_agent = "bad\r\nagent";
    CHECK_STATUS(mmrl_create(&config, &instance), MMRL_ERR_INVALID_ARGUMENT);
}

static void test_variants(void) {
    mmrl_config config;
    mmrl_instance *instance;
    mmrl_result *result = NULL;

    mmrl_config_init(&config);
    config.disable_generic = 1;
    instance = create("adapters/variants", serve_fixture, NULL, &config);
    if (!instance) return;
    CHECK(mmrl_adapter_count(instance) == 2);
    CHECK(str_eq(mmrl_adapter_name(instance, 0), "multi"));
    CHECK(str_eq(mmrl_adapter_name(instance, 1), "multi:two"));
    CHECK_STATUS(mmrl_discover(instance, "https://two.example.com/v", &result), MMRL_OK);
    if (result) {
        CHECK(str_eq(mmrl_result_adapter(result), "multi:two"));
        CHECK(str_eq(mmrl_result_string(result, "extractor_key"), "MultiTwo"));
        CHECK(str_eq(mmrl_result_string(result, "id"), "multi:two"));
        mmrl_result_free(result);
        result = NULL;
    }
    CHECK_STATUS(mmrl_discover(instance, "https://one.example.com/v", &result), MMRL_OK);
    if (result) {
        CHECK(str_eq(mmrl_result_string(result, "id"), "multi"));
        mmrl_result_free(result);
    }
    mmrl_destroy(instance);

    expect_create_failure("adapters/bad-variant", MMRL_ERR_ADAPTER);
    CHECK(strstr(mmrl_last_create_error(), "variant") != NULL);
}

static void test_app_links(void) {
    mmrl_config config;
    mmrl_instance *instance;
    mmrl_result *result = NULL;

    mmrl_config_init(&config);
    instance = create("adapters/app-links", serve_fixture, NULL, &config);
    if (!instance) return;
    CHECK_STATUS(mmrl_initialize(instance, "exampleapp://video/7"), MMRL_OK);
    CHECK_STATUS(mmrl_discover(instance, "exampleapp://video/7", &result), MMRL_OK);
    if (result) {
        CHECK(str_eq(mmrl_result_adapter(result), "app"));
        CHECK(str_eq(mmrl_result_string(result, "id"), "7"));
        CHECK(str_eq(mmrl_result_string(result, "original_url"), "exampleapp://video/7"));
        mmrl_result_free(result);
        result = NULL;
    }
    /* EXAMPLEAPP: schemes are case-insensitive, as in a web URL. */
    CHECK_STATUS(mmrl_discover(instance, "EXAMPLEAPP://video/8", &result), MMRL_OK);
    if (result) {
        CHECK(str_eq(mmrl_result_string(result, "id"), "8"));
        mmrl_result_free(result);
        result = NULL;
    }
    /* A link of the scheme that the adapter's urls do not take: not handed to generic discovery. */
    CHECK_STATUS(mmrl_discover(instance, "exampleapp://user/7", &result), MMRL_ERR_UNSUPPORTED);
    CHECK(str_eq(mmrl_last_error(instance), "Unsupported URL: exampleapp://user/7"));
    /* A scheme no adapter claims is not a URL mmrl takes. */
    CHECK_STATUS(mmrl_discover(instance, "otherapp://video/7", &result), MMRL_ERR_INVALID_ARGUMENT);
    mmrl_destroy(instance);

    expect_create_failure("adapters/bad-schemes", MMRL_ERR_ADAPTER);
    CHECK(strstr(mmrl_last_create_error(), "schemes") != NULL);
}

static int number_is(const mmrl_result *result, const char *field, double expected) {
    double v = -1;
    return mmrl_result_number(result, field, &v) == 1 && v == expected;
}

static int json_has(const mmrl_result *result, const char *needle) {
    const char *json = mmrl_result_json(result);
    if (json && strstr(json, needle)) return 1;
    fprintf(stderr, "  JSON lacks %s\n  in %s\n", needle, json ? json : "(null)");
    return 0;
}

static void test_info_model(void) {
    mmrl_instance *instance = create("adapters/catalog", NULL, NULL, NULL);
    mmrl_result *result = NULL;
    const mmrl_media *m;
    if (!instance) return;
    CHECK(str_eq(mmrl_adapter_search_prefix(instance, 0), "catsearch"));
    CHECK(mmrl_adapter_search_prefix(instance, 1) == NULL);

    CHECK_STATUS(mmrl_discover(instance, "https://catalog.example/video/42", &result), MMRL_OK);
    if (result) {
        CHECK(mmrl_result_get_kind(result) == MMRL_RESULT_VIDEO);
        CHECK(str_eq(mmrl_result_string(result, "id"), "42"));
        CHECK(str_eq(mmrl_result_title(result), "Catalog video 42"));
        CHECK(str_eq(mmrl_result_string(result, "uploader"), "Catalog Channel"));
        CHECK(str_eq(mmrl_result_string(result, "upload_date"), "20231114"));
        CHECK(str_eq(mmrl_result_string(result, "duration_string"), "1:02:05"));
        CHECK(str_eq(mmrl_result_string(result, "webpage_url"), "https://catalog.example/video/42"));
        CHECK(str_eq(mmrl_result_string(result, "webpage_url_domain"), "catalog.example"));
        CHECK(str_eq(mmrl_result_string(result, "extractor"), "catalog"));
        CHECK(str_eq(mmrl_result_string(result, "extractor_key"), "Catalog"));
        CHECK(str_eq(mmrl_result_string(result, "thumbnail"), "https://catalog.example/thumb/42/large.jpg")); /* The last after sorting. */
        CHECK(mmrl_result_string(result, "view_count") == NULL); /* A number, not text. */
        CHECK(number_is(result, "duration", 3725.5));
        CHECK(number_is(result, "timestamp", 1700000000));
        CHECK(number_is(result, "view_count", 12345));
        CHECK(mmrl_result_number(result, "title", NULL) == 0);
        CHECK(mmrl_result_number(result, "nothing", NULL) == 0);
        CHECK(mmrl_result_entry_count(result) == 0 && !mmrl_result_has_more(result));

        CHECK(mmrl_result_media_count(result) == 4);
        m = mmrl_result_media(result, 0);
        CHECK(m && str_eq(m->vcodec, "avc1.64001F") && str_eq(m->acodec, "mp4a.40.2") && m->fps == 30 &&
              m->filesize == 1048576 && str_eq(m->format_note, "720p"));
        m = mmrl_result_media(result, 2);
        CHECK(m && m->asr == 44100 && m->audio_channels == 2 && m->abr_kbps == 128 && str_eq(m->language, "en") &&
              m->vcodec == NULL);

        CHECK(json_has(result, "{\"id\": \"42\", \"title\": \"Catalog video 42\""));
        CHECK(json_has(result, "\"description\": \"Line one.\\nLine two.\""));
        CHECK(json_has(result, "\"tags\": [\"cats\", \"tests\"]"));
        /* The last chapter ends with the video, as yt-dlp's process_video_result fills it. Whole-number times
           stay integers, as they do in Python. */
        CHECK(json_has(result, "\"chapters\": [{\"start_time\": 0, \"end_time\": 60, \"title\": \"Intro\"}, "
                               "{\"start_time\": 60, \"title\": \"Main\", \"end_time\": 3725.5}]"));
        CHECK(json_has(result, "\"subtitles\": {\"de\": [{\"url\": \"https://catalog.example/subs/42.de.vtt\", \"ext\": \"vtt\"}], \"en\": "));
        CHECK(json_has(result, "\"format_id\": \"720p\", \"format_note\": \"720p\", \"url\": \"https://catalog.example/media/42/720.mp4\", "
                               "\"ext\": \"mp4\", \"protocol\": \"https\", \"width\": 1280, \"height\": 720, \"fps\": 30"));
        CHECK(json_has(result, "\"format\": \"720p - 1280x720 (720p)\""));
        CHECK(json_has(result, "\"format_id\": \"hls\", \"url\": \"https://catalog.example/media/42/master.m3u8\", "
                               "\"ext\": \"mp4\", \"protocol\": \"m3u8_native\""));
        CHECK(json_has(result, "\"vcodec\": \"none\", \"acodec\": \"mp4a.40.2\", \"abr\": 128, \"asr\": 44100"));
        CHECK(json_has(result, "\"resolution\": \"audio only\""));
        CHECK(json_has(result, "{\"url\": \"https://catalog.example/poster/42.jpg\", \"id\": \"poster\"}"));
        CHECK(json_has(result, "\"is_live\": false"));
        CHECK(json_has(result, "\"original_url\": \"https://catalog.example/video/42\""));
        CHECK(json_has(result, "\"_type\": \"video\"}"));
        /* The poster is a thumbnail in JSON, not a format. */
        CHECK(strstr(mmrl_result_json(result), "\"format_id\": \"poster\"") == NULL);
        CHECK(mmrl_result_json(result) == mmrl_result_json(result)); /* Built once. */
        mmrl_result_free(result);
        result = NULL;
    }

    /* An adapter can point to another page; MMRL follows it. */
    CHECK_STATUS(mmrl_discover(instance, "https://catalog.example/embed-of/5", &result), MMRL_OK);
    if (result) {
        CHECK(str_eq(mmrl_result_url(result), "https://catalog.example/embed-of/5"));
        CHECK(str_eq(mmrl_result_string(result, "webpage_url"), "https://catalog.example/video/5"));
        CHECK(str_eq(mmrl_result_string(result, "original_url"), "https://catalog.example/embed-of/5"));
        CHECK(str_eq(mmrl_result_string(result, "id"), "5"));
        mmrl_result_free(result);
        result = NULL;
    }
    CHECK_STATUS(mmrl_discover(instance, "https://catalog.example/loop", &result), MMRL_ERR_INVALID_RESULT);
    CHECK(strstr(mmrl_last_error(instance), "points back") != NULL);
    CHECK_STATUS(mmrl_discover(instance, "https://catalog.example/hop1", &result), MMRL_ERR_LIMIT);
    CHECK_STATUS(mmrl_discover(instance, "https://catalog.example/hop2", &result), MMRL_OK);
    mmrl_result_free(result);
    result = NULL;

    {
        static const char *const bad[][2] = {
            {"unknown_field", "colour is not a result field"},
            {"bad_date", "upload_date must be a date written YYYYMMDD"},
            {"chapters_order", "chapters[2] starts before"},
            {"media_on_playlist", "media is only allowed on a video"},
            {"nested_playlist", "entries[1].type cannot be \"playlist\""},
            {"url_without_url", "url is required"},
            {"bad_codec", "media[1].vcodec must be a codec name"},
            {"bad_type", "type must be \"video\", \"playlist\" or \"url\""},
            {"bad_range", "media[1].dynamic_range must be SDR"},
            {"bad_drm", "media[1].has_drm must be a boolean"},
        };
        size_t i;
        char url[128];
        for (i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
            snprintf(url, sizeof url, "https://catalog.example/bad/%s", bad[i][0]);
            CHECK_STATUS(mmrl_discover(instance, url, &result), MMRL_ERR_INVALID_RESULT);
            if (!strstr(mmrl_last_error(instance), bad[i][1])) {
                fprintf(stderr, "  %s: unexpected message: %s\n", bad[i][0], mmrl_last_error(instance));
                ++failures;
            }
        }
        /* A list may hold a video with no media, as a yt-dlp extractor's list can. */
        CHECK_STATUS(mmrl_discover(instance, "https://catalog.example/bad/empty_entry", &result), MMRL_OK);
        if (result) {
            CHECK(mmrl_result_entry_count(result) == 1);
            CHECK(mmrl_result_entry(result, 0) && mmrl_result_media_count(mmrl_result_entry(result, 0)) == 0);
            mmrl_result_free(result);
            result = NULL;
        }
    }
    mmrl_destroy(instance);
}

static void test_playlists(void) {
    mmrl_instance *instance = create("adapters/catalog", NULL, NULL, NULL);
    mmrl_result *page1 = NULL, *page2 = NULL, *page3 = NULL, *page4 = NULL;
    const mmrl_result *entry;
    if (!instance) return;

    CHECK_STATUS(mmrl_discover(instance, "https://catalog.example/playlist/1", &page1), MMRL_OK);
    if (!page1) {
        mmrl_destroy(instance);
        return;
    }
    CHECK(mmrl_result_get_kind(page1) == MMRL_RESULT_PLAYLIST);
    CHECK(str_eq(mmrl_result_string(page1, "id"), "PL1"));
    CHECK(number_is(page1, "playlist_count", 9));
    CHECK(mmrl_result_media_count(page1) == 0);
    CHECK(mmrl_result_entry_count(page1) == 3);
    CHECK(mmrl_result_has_more(page1));
    entry = mmrl_result_entry(page1, 0);
    CHECK(entry && mmrl_result_get_kind(entry) == MMRL_RESULT_URL);
    CHECK(str_eq(mmrl_result_url(entry), "https://catalog.example/video/1"));
    CHECK(str_eq(mmrl_result_adapter(entry), "catalog"));
    /* The catalog adapter lists no URL patterns, so it reads no id from the URL. */
    CHECK(mmrl_result_temp_id(entry) == NULL);
    CHECK(mmrl_result_temp_id(page1) == NULL);
    CHECK(str_eq(mmrl_result_title(entry), "Catalog video 1"));
    CHECK(number_is(entry, "duration", 60));
    CHECK(mmrl_result_entry(page1, 3) == NULL);
    CHECK(json_has(page1, "\"entries\": [{\"_type\": \"url\", \"url\": \"https://catalog.example/video/1\", \"ie_key\": \"Catalog\", "
                          "\"id\": \"1\", \"title\": \"Catalog video 1\", \"duration\": 60"));
    CHECK(json_has(page1, "\"_type\": \"playlist\"}"));
    CHECK(json_has(mmrl_result_entry(page1, 1), "{\"_type\": \"url\""));

    CHECK_STATUS(mmrl_discover_more(instance, page1, &page2), MMRL_OK);
    if (page2) {
        CHECK(mmrl_result_get_kind(page2) == MMRL_RESULT_PLAYLIST);
        CHECK(str_eq(mmrl_result_string(page2, "id"), "PL1")); /* Inherited. */
        CHECK(str_eq(mmrl_result_url(page2), "https://catalog.example/playlist/1"));
        CHECK(mmrl_result_entry_count(page2) == 3);
        CHECK(str_eq(mmrl_result_url(mmrl_result_entry(page2, 0)), "https://catalog.example/video/4"));
        CHECK(mmrl_result_has_more(page2));
        CHECK_STATUS(mmrl_discover_more(instance, page2, &page3), MMRL_OK);
        if (page3) {
            CHECK(!mmrl_result_has_more(page3));
            CHECK_STATUS(mmrl_discover_more(instance, page3, &page4), MMRL_ERR_INVALID_ARGUMENT);
            CHECK(page4 == NULL);
            mmrl_result_free(page3);
        }
        mmrl_result_free(page2);
    }
    CHECK_STATUS(mmrl_discover_more(instance, NULL, &page2), MMRL_ERR_INVALID_ARGUMENT);
    mmrl_result_free(page1);

    /* A "url" entry is discovered on its own; a url_transparent one keeps its fields, not its id. */
    CHECK_STATUS(mmrl_discover(instance, "https://catalog.example/transparent", &page1), MMRL_OK);
    if (page1) {
        mmrl_result *video = NULL;
        CHECK_STATUS(mmrl_discover_entry(instance, mmrl_result_entry(page1, 0), &video), MMRL_OK);
        if (video) {
            CHECK(mmrl_result_get_kind(video) == MMRL_RESULT_VIDEO);
            CHECK(str_eq(mmrl_result_string(video, "id"), "7"));
            CHECK(str_eq(mmrl_result_title(video), "Entry title"));
            CHECK(number_is(video, "duration", 61));
            CHECK(str_eq(mmrl_result_string(video, "duration_string"), "1:01"));
            CHECK(str_eq(mmrl_result_string(video, "webpage_url"), "https://catalog.example/video/7"));
            mmrl_result_free(video);
            video = NULL;
        }
        CHECK_STATUS(mmrl_discover_entry(instance, mmrl_result_entry(page1, 1), &video), MMRL_OK);
        if (video) {
            CHECK(str_eq(mmrl_result_string(video, "id"), "8"));
            CHECK(str_eq(mmrl_result_title(video), "Catalog video 8"));
            mmrl_result_free(video);
            video = NULL;
        }
        CHECK_STATUS(mmrl_discover_entry(instance, page1, &video), MMRL_ERR_INVALID_ARGUMENT);
        CHECK(video == NULL);
        CHECK_STATUS(mmrl_discover_entry(instance, NULL, &video), MMRL_ERR_INVALID_ARGUMENT);
        mmrl_result_free(page1);
    }

    /* Entries can be whole videos too. */
    CHECK_STATUS(mmrl_discover(instance, "https://catalog.example/inline", &page1), MMRL_OK);
    if (page1) {
        entry = mmrl_result_entry(page1, 0);
        CHECK(entry && mmrl_result_get_kind(entry) == MMRL_RESULT_VIDEO && mmrl_result_media_count(entry) == 4);
        CHECK(entry && mmrl_result_url(entry) == NULL);
        CHECK(str_eq(mmrl_result_string(entry, "id"), "i1"));
        entry = mmrl_result_entry(page1, 1);
        CHECK(entry && mmrl_result_adapter(entry) == NULL); /* Nothing handles elsewhere.example without generic. */
        CHECK(json_has(page1, "\"formats\": ["));
        CHECK(number_is(page1, "playlist_count", 2));
        mmrl_result_free(page1);
    }
    mmrl_destroy(instance);
}

static void test_search(void) {
    mmrl_instance *instance = create("adapters/catalog", NULL, NULL, NULL);
    mmrl_result *result = NULL, *more = NULL;
    if (!instance) return;

    CHECK_STATUS(mmrl_discover(instance, "catsearch:tabby cats", &result), MMRL_OK);
    if (result) {
        CHECK(mmrl_result_get_kind(result) == MMRL_RESULT_PLAYLIST);
        CHECK(mmrl_result_entry_count(result) == 1);
        CHECK(!mmrl_result_has_more(result));
        CHECK(str_eq(mmrl_result_url(result), "catsearch:tabby cats"));
        CHECK(str_eq(mmrl_result_title(result), "tabby cats"));
        CHECK(str_eq(mmrl_result_title(mmrl_result_entry(result, 0)), "tabby cats 1"));
        mmrl_result_free(result);
        result = NULL;
    }
    /* Seven results take two pages of four: the second page stops at seven, and the list ends there. */
    CHECK_STATUS(mmrl_discover(instance, "catsearch7:tabby", &result), MMRL_OK);
    if (result) {
        CHECK(mmrl_result_entry_count(result) == 4);
        CHECK(mmrl_result_has_more(result));
        CHECK_STATUS(mmrl_discover_more(instance, result, &more), MMRL_OK);
        if (more) {
            CHECK(mmrl_result_entry_count(more) == 3);
            CHECK(str_eq(mmrl_result_title(mmrl_result_entry(more, 2)), "tabby 7"));
            CHECK(!mmrl_result_has_more(more));
            mmrl_result_free(more);
            more = NULL;
        }
        mmrl_result_free(result);
        result = NULL;
    }
    /* A count larger than the list: the pages end with the list. */
    CHECK_STATUS(mmrl_discover(instance, "catsearch50:tabby", &result), MMRL_OK);
    if (result) {
        size_t total = mmrl_result_entry_count(result);
        mmrl_result *page = result;
        int pages = 1;
        while (mmrl_result_has_more(page) && pages < 10) {
            mmrl_result *next = NULL;
            CHECK_STATUS(mmrl_discover_more(instance, page, &next), MMRL_OK);
            if (page != result) mmrl_result_free(page);
            if (!next) break;
            page = next;
            total += mmrl_result_entry_count(page);
            ++pages;
        }
        if (page != result) mmrl_result_free(page);
        CHECK(total == 10); /* Only ten exist. */
        CHECK(pages == 3);
        mmrl_result_free(result);
        result = NULL;
    }
    /* A count that one page holds comes complete. */
    CHECK_STATUS(mmrl_discover(instance, "catsearch3:tabby", &result), MMRL_OK);
    if (result) {
        CHECK(mmrl_result_entry_count(result) == 3);
        CHECK(!mmrl_result_has_more(result));
        CHECK(number_is(result, "playlist_count", 3));
        mmrl_result_free(result);
        result = NULL;
    }
    /* "all" gives the first page and lets the caller page. */
    CHECK_STATUS(mmrl_discover(instance, "catsearchall:tabby", &result), MMRL_OK);
    if (result) {
        CHECK(mmrl_result_entry_count(result) == 4);
        CHECK(mmrl_result_has_more(result));
        CHECK_STATUS(mmrl_discover_more(instance, result, &more), MMRL_OK);
        if (more) {
            CHECK(mmrl_result_entry_count(more) == 4);
            CHECK(str_eq(mmrl_result_title(mmrl_result_entry(more, 0)), "tabby 5"));
            mmrl_result_free(more);
        }
        mmrl_result_free(result);
        result = NULL;
    }
    CHECK_STATUS(mmrl_discover(instance, "catsearch0:tabby", &result), MMRL_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(mmrl_discover(instance, "catsearch:", &result), MMRL_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(mmrl_discover(instance, "dogsearch:rex", &result), MMRL_ERR_UNSUPPORTED);
    CHECK_STATUS(mmrl_discover(instance, "catsearchx:tabby", &result), MMRL_ERR_UNSUPPORTED);
    CHECK_STATUS(mmrl_discover(instance, "ftp://catalog.example/video/1", &result), MMRL_ERR_INVALID_ARGUMENT);
    CHECK(result == NULL);
    mmrl_destroy(instance);
}

static void test_generic_embeds(void) {
    mmrl_instance *instance = create("adapters/catalog", serve_fixture, NULL, NULL);
    mmrl_result *result = NULL;
    if (!instance) return;

    /* One known player among unknown iframes: MMRL follows it into the catalog adapter. */
    CHECK_STATUS(mmrl_discover(instance, "https://generic.example/embed.html", &result), MMRL_OK);
    if (result) {
        CHECK(str_eq(mmrl_result_adapter(result), "catalog"));
        CHECK(str_eq(mmrl_result_string(result, "id"), "7"));
        CHECK(str_eq(mmrl_result_string(result, "original_url"), "https://generic.example/embed.html"));
        CHECK(str_eq(mmrl_result_string(result, "webpage_url"), "https://catalog.example/video/7"));
        mmrl_result_free(result);
        result = NULL;
    }
    /* Several players: a playlist of URL entries. */
    CHECK_STATUS(mmrl_discover(instance, "https://generic.example/embeds.html", &result), MMRL_OK);
    if (result) {
        CHECK(str_eq(mmrl_result_adapter(result), "generic"));
        CHECK(mmrl_result_get_kind(result) == MMRL_RESULT_PLAYLIST);
        CHECK(str_eq(mmrl_result_title(result), "Two players"));
        CHECK(mmrl_result_entry_count(result) == 2);
        CHECK(str_eq(mmrl_result_url(mmrl_result_entry(result, 1)), "https://catalog.example/video/2"));
        CHECK(str_eq(mmrl_result_adapter(mmrl_result_entry(result, 1)), "catalog"));
        CHECK(str_eq(mmrl_result_string(result, "id"), "embeds"));
        mmrl_result_free(result);
        result = NULL;
    }
    /* og:video pointing to a player page, which itself points on. */
    CHECK_STATUS(mmrl_discover(instance, "https://generic.example/og-player.html", &result), MMRL_OK);
    if (result) {
        CHECK(str_eq(mmrl_result_string(result, "id"), "9"));
        mmrl_result_free(result);
        result = NULL;
    }
    mmrl_destroy(instance);
}

static const char *select_one(mmrl_instance *instance, const mmrl_result *result, const char *format,
                              const char *sort, unsigned int flags, mmrl_selection **out) {
    mmrl_select_options options;
    mmrl_status status;
    mmrl_select_options_init(&options);
    options.format = format;
    options.format_sort = sort;
    options.flags = flags;
    status = mmrl_select_formats(instance, result, &options, out);
    if (status != MMRL_OK) return mmrl_status_string(status);
    return mmrl_selection_count(*out) ? mmrl_selection_format_id(*out, 0) : "";
}

static int pick_is(mmrl_instance *instance, const mmrl_result *result, const char *format, const char *sort,
                   unsigned int flags, const char *expected) {
    mmrl_selection *selection = NULL;
    const char *got = select_one(instance, result, format, sort, flags, &selection);
    int ok = str_eq(got, expected);
    if (!ok) fprintf(stderr, "  -f \"%s\" -S \"%s\" picked %s, expected %s (%s)\n", format ? format : "", sort ? sort : "",
                     got ? got : "(null)", expected, mmrl_last_error(instance));
    mmrl_selection_free(selection);
    return ok;
}

static void test_format_selection(void) {
    mmrl_instance *instance = create("adapters/catalog", NULL, NULL, NULL);
    mmrl_result *result = NULL;
    mmrl_result *live = NULL;
    mmrl_result *playlist = NULL;
    mmrl_selection *selection = NULL;
    mmrl_select_options options;
    const mmrl_media *m;
    if (!instance) return;

    CHECK_STATUS(mmrl_discover(instance, "https://catalog.example/formats", &result), MMRL_OK);
    if (!result) {
        mmrl_destroy(instance);
        return;
    }
    m = mmrl_result_media(result, 5);
    CHECK(m && str_eq(m->dynamic_range, "HDR10") && !m->has_drm);
    m = mmrl_result_media(result, 6);
    CHECK(m && m->has_drm == 1 && m->dynamic_range == NULL);
    CHECK(json_has(result, "\"dynamic_range\": \"HDR10\""));
    CHECK(json_has(result, "\"has_drm\": true"));
    CHECK(json_has(result, "\"preference\": -2000"));
    CHECK(json_has(result, "\"filesize_approx\": 50000000"));
    CHECK(json_has(result, "\"formats\": [{\"format_id\": \"hdr\""));

    /* The default: best video with the best audio, or the best single file. */
    CHECK_STATUS(mmrl_select_formats(instance, result, NULL, &selection), MMRL_OK);
    if (selection) {
        CHECK(mmrl_selection_count(selection) == 1);
        CHECK(str_eq(mmrl_selection_format_id(selection, 0), "248+251"));
        CHECK(str_eq(mmrl_selection_ext(selection, 0), "webm"));
        CHECK(mmrl_selection_stream_count(selection, 0) == 2);
        m = mmrl_selection_stream(selection, 0, 0);
        CHECK(m && str_eq(m->format_id, "248") && str_eq(m->url, "https://catalog.example/media/f/248.webm"));
        m = mmrl_selection_stream(selection, 0, 1);
        CHECK(m && str_eq(m->format_id, "251") && m->kind == MMRL_MEDIA_AUDIO);
        CHECK(mmrl_selection_stream(selection, 0, 2) == NULL);
        CHECK(mmrl_selection_stream(selection, 1, 0) == NULL);
        CHECK(mmrl_selection_format_id(selection, 1) == NULL);
        CHECK(mmrl_selection_sorted_count(selection) == 7);
        m = mmrl_selection_sorted(selection, 0);
        CHECK(m && str_eq(m->format_id, "drm")); /* Listed, never selected. */
        m = mmrl_selection_sorted(selection, 6);
        CHECK(m && str_eq(m->format_id, "hdr")); /* Hidden by its preference. */
        CHECK(mmrl_selection_sorted(selection, 7) == NULL);
        CHECK(strstr(mmrl_selection_json(selection), "\"format_id\": \"248+251\", \"ext\": \"webm\"") != NULL);
        CHECK(strstr(mmrl_selection_json(selection), "\"requested_downloads\": [{\"requested_formats\": [{") != NULL);
        CHECK(strstr(mmrl_selection_json(selection), "{\"id\": \"formats\", \"title\": \"Many formats\"") ==
              mmrl_selection_json(selection));
        mmrl_selection_free(selection);
        selection = NULL;
    }

    CHECK(pick_is(instance, result, "b", NULL, 0, "18"));
    CHECK(pick_is(instance, result, "137+140", NULL, 0, "137+140"));
    CHECK(pick_is(instance, result, "bv[ext=mp4]+ba[ext=m4a]/b", NULL, 0, "137+140"));
    CHECK(pick_is(instance, result, "hdr", NULL, 0, "hdr"));
    CHECK(pick_is(instance, result, "bv[height>=2160]", NULL, 0, "hdr"));
    CHECK(pick_is(instance, result, "drm", NULL, 0, "requested format is not available"));
    CHECK(strstr(mmrl_last_error(instance), "Requested format is not available") != NULL ||
          strstr(mmrl_last_error(instance), "requested format is not available") != NULL);
    CHECK(pick_is(instance, result, "bv*", "+res", 0, "18"));
    CHECK(pick_is(instance, result, "bv", "vcodec:h264", 0, "137"));
    CHECK(pick_is(instance, result, NULL, NULL, MMRL_SELECT_NO_MERGE, "18"));
    CHECK(pick_is(instance, result, "bv+", NULL, 0, "invalid argument"));
    CHECK(pick_is(instance, result, NULL, "res;720", 0, "invalid argument"));

    select_one(instance, result, "bv,ba", NULL, 0, &selection);
    if (selection) {
        CHECK(mmrl_selection_count(selection) == 2);
        CHECK(str_eq(mmrl_selection_format_id(selection, 1), "251"));
        CHECK(str_eq(mmrl_selection_ext(selection, 1), "webm"));
        mmrl_selection_free(selection);
        selection = NULL;
    }

    mmrl_select_options_init(&options);
    options.format = "137+251";
    options.merge_output_format = "mp4";
    CHECK_STATUS(mmrl_select_formats(instance, result, &options, &selection), MMRL_OK);
    CHECK(selection && str_eq(mmrl_selection_ext(selection, 0), "mp4"));
    mmrl_selection_free(selection);
    selection = NULL;
    options.merge_output_format = "m p4";
    CHECK_STATUS(mmrl_select_formats(instance, result, &options, &selection), MMRL_ERR_INVALID_ARGUMENT);
    CHECK(selection == NULL);
    options.struct_size = 0;
    CHECK_STATUS(mmrl_select_formats(instance, result, &options, &selection), MMRL_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(mmrl_select_formats(instance, NULL, NULL, &selection), MMRL_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(mmrl_select_formats(NULL, result, NULL, &selection), MMRL_ERR_INVALID_ARGUMENT);

    /* Live streams prefer one file unless they are recorded from the start, and then only the formats
       read from the start count. */
    CHECK_STATUS(mmrl_discover(instance, "https://catalog.example/live", &live), MMRL_OK);
    if (live) {
        CHECK(pick_is(instance, live, NULL, NULL, 0, "av"));
        CHECK(pick_is(instance, live, "v+a", NULL, 0, "v+a"));
        CHECK(pick_is(instance, live, NULL, NULL, MMRL_SELECT_LIVE_FROM_START, "start-v+start-a"));
        CHECK_STATUS(mmrl_select_formats(instance, live, NULL, &selection), MMRL_OK);
        if (selection) {
            CHECK(!str_eq(mmrl_selection_format_id(selection, 0), "start-v"));
            mmrl_selection_free(selection);
            selection = NULL;
        }
        mmrl_result_free(live);
        live = NULL;
    }
    /* A live stream with no formats from its start has nothing to record from the start. */
    CHECK_STATUS(mmrl_discover(instance, "https://catalog.example/live-now", &live), MMRL_OK);
    if (live) {
        mmrl_select_options_init(&options);
        options.flags = MMRL_SELECT_LIVE_FROM_START;
        CHECK_STATUS(mmrl_select_formats(instance, live, &options, &selection), MMRL_ERR_NO_FORMAT);
        CHECK(selection == NULL);
        CHECK(strstr(mmrl_last_error(instance), "--live-from-start is passed") != NULL);
        mmrl_result_free(live);
    }

    CHECK_STATUS(mmrl_discover(instance, "https://catalog.example/playlist/1", &playlist), MMRL_OK);
    if (playlist) {
        CHECK_STATUS(mmrl_select_formats(instance, playlist, NULL, &selection), MMRL_ERR_INVALID_ARGUMENT);
        mmrl_result_free(playlist);
    }

    CHECK(mmrl_selection_count(NULL) == 0 && mmrl_selection_json(NULL) == NULL && mmrl_selection_sorted(NULL, 0) == NULL);
    mmrl_selection_free(NULL);
    mmrl_result_free(result);
    mmrl_destroy(instance);
}

static void test_version(void) {
    CHECK(mmrl_abi_version() == MMRL_ABI_VERSION);
    CHECK(mmrl_version() && strlen(mmrl_version()) >= 5);
}

/* The messages the adapters log, one per line. */
static char login_log[4096];

static void collect_log(void *user_data, mmrl_log_level level, const char *message) {
    (void)user_data;
    (void)level;
    if (strlen(login_log) + strlen(message) + 2 < sizeof login_log) {
        strcat(login_log, message);
        strcat(login_log, "\n");
    }
}

static mmrl_status answer_777(void *user_data, const char *prompt, char *answer, size_t answer_size) {
    ++*(int *)user_data;
    CHECK(str_eq(prompt, "Type two-factor verification code and press [Return]: "));
    if (answer_size < 4) return MMRL_ERR_INVALID_ARGUMENT;
    strcpy(answer, "777");
    return MMRL_OK;
}

static mmrl_instance *login_instance(const char *username, const char *password, mmrl_prompt_fn prompt, int *asked) {
    mmrl_login_options login;
    mmrl_instance *instance = create("adapters/login", NULL, NULL, NULL);
    login_log[0] = '\0';
    mmrl_set_log(instance, collect_log, NULL);
    mmrl_login_options_init(&login);
    login.username = username;
    login.password = password;
    login.video_password = "vp";
    login.prompt = prompt;
    login.prompt_user_data = asked;
    CHECK_STATUS(mmrl_set_login(instance, &login), MMRL_OK);
    return instance;
}

/* mmrl_set_http_headers: checked, title-cased, and listed on each format of a selection. */
static void test_http_headers(void) {
    mmrl_instance *instance = create("adapters/catalog", NULL, NULL, NULL);
    mmrl_result *result = NULL;
    mmrl_selection *selection = NULL;
    const char *good[] = {"x-api-key", "  1234 ", "accept-language", "fr", "X-API-KEY", "5678"};
    const char *host[] = {"Host", "evil.example"};
    const char *cookie[] = {"Cookie", "a=b"};
    const char *broken[] = {"X-Bad", "a\r\nb"};
    const char *badname[] = {"X Bad", "1"};
    if (!instance) return;
    CHECK_STATUS(mmrl_set_http_headers(instance, host, 1), MMRL_ERR_INVALID_ARGUMENT);
    CHECK(strstr(mmrl_last_error(instance), "transport sets itself") != NULL);
    CHECK_STATUS(mmrl_set_http_headers(instance, cookie, 1), MMRL_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(mmrl_set_http_headers(instance, broken, 1), MMRL_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(mmrl_set_http_headers(instance, badname, 1), MMRL_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(mmrl_set_http_headers(instance, NULL, 1), MMRL_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(mmrl_set_http_headers(instance, good, 3), MMRL_OK);
    CHECK_STATUS(mmrl_discover(instance, "https://catalog.example/formats", &result), MMRL_OK);
    if (result) {
        CHECK_STATUS(mmrl_select_formats(instance, result, NULL, &selection), MMRL_OK);
        if (selection) {
            const char *json = mmrl_selection_json(selection);
            /* The default User-Agent first, then the names title-cased; the later X-Api-Key wins. */
            CHECK(json && strstr(json, "\"http_headers\": {\"User-Agent\": \"mmrl/") != NULL);
            CHECK(json && strstr(json, "\"X-Api-Key\": \"5678\", \"Accept-Language\": \"fr\"}") != NULL);
            mmrl_selection_free(selection);
        }
        mmrl_result_free(result);
    }
    mmrl_destroy(instance);
}

/* mmrl_set_browser_cookies: names checked, Firefox read when the cookies are first needed, failures read again. */
static void test_browser_cookies(void) {
    mmrl_instance *instance = create("adapters/catalog", NULL, NULL, NULL);
    char profile[1024];
    if (!instance) return;
    CHECK_STATUS(mmrl_set_browser_cookies(instance, "netscape", NULL, NULL, NULL, NULL, NULL), MMRL_ERR_INVALID_ARGUMENT);
    CHECK(strstr(mmrl_last_error(instance), "unsupported browser specified for cookies: \"netscape\"") != NULL);
    CHECK_STATUS(mmrl_set_browser_cookies(instance, "chrome", NULL, "gnome", NULL, NULL, NULL), MMRL_ERR_INVALID_ARGUMENT);
    CHECK(strstr(mmrl_last_error(instance), "unsupported keyring specified for cookies: \"GNOME\"") != NULL);
    CHECK_STATUS(mmrl_set_browser_cookies(instance, NULL, NULL, NULL, NULL, NULL, NULL), MMRL_ERR_INVALID_ARGUMENT);

    /* A profile folder with no cookies.sqlite: the error each time the cookies are needed. */
    fixture_path(profile, sizeof profile, "browser/ffempty/");
    login_log[0] = 0;
    CHECK_STATUS(mmrl_set_browser_cookies(instance, "FireFox", profile, NULL, NULL, collect_log, NULL), MMRL_OK);
    CHECK_STATUS(mmrl_load_cookies(instance, NULL, NULL, NULL), MMRL_ERR_COOKIES);
    CHECK(strstr(mmrl_last_error(instance), "could not find firefox cookies database in") != NULL);
    CHECK_STATUS(mmrl_load_cookies(instance, NULL, NULL, NULL), MMRL_ERR_COOKIES);
    CHECK(strncmp(login_log, "Extracting cookies from firefox\ncould not find firefox cookies database in", 74) == 0);

    /* Another call replaces the browser; the Shopping container holds one cookie. */
    fixture_path(profile, sizeof profile, "browser/ff17/");
    login_log[0] = 0;
    CHECK_STATUS(mmrl_set_browser_cookies(instance, "firefox", profile, NULL, "Shopping", collect_log, NULL), MMRL_OK);
    CHECK_STATUS(mmrl_load_cookies(instance, NULL, NULL, NULL), MMRL_OK);
    CHECK(strstr(login_log, "Extracting cookies from firefox\n") == login_log);
    CHECK(strstr(login_log, "Only loading cookies from firefox container \"Shopping\", ID 12\n") != NULL);
    CHECK(strstr(login_log, "Extracted 1 cookies from firefox\n") != NULL);
    /* Read once: a later need reads nothing. */
    login_log[0] = 0;
    CHECK_STATUS(mmrl_load_cookies(instance, NULL, NULL, NULL), MMRL_OK);
    CHECK(login_log[0] == 0);

    /* A Chromium browser with a profile folder that holds no cookie database. */
    fixture_path(profile, sizeof profile, "browser/no-such-edge-profile");
    login_log[0] = 0;
    CHECK_STATUS(mmrl_set_browser_cookies(instance, "edge", profile, NULL, NULL, collect_log, NULL), MMRL_OK);
    CHECK_STATUS(mmrl_load_cookies(instance, NULL, NULL, NULL), MMRL_ERR_COOKIES);
    CHECK(strncmp(mmrl_last_error(instance), "could not find edge cookies database in \"", 41) == 0);
    mmrl_destroy(instance);
}

static void test_login(void) {
    mmrl_result *result = NULL;
    mmrl_login_options login;
    int asked = 0;
    mmrl_instance *instance = login_instance("alice", "pw", NULL, NULL);

    /* Signed in once, before the first discovery. */
    CHECK_STATUS(mmrl_initialize(instance, "https://login.example/v/1"), MMRL_OK);
    CHECK_STATUS(mmrl_discover(instance, "https://login.example/v/1", &result), MMRL_OK);
    CHECK(str_eq(mmrl_result_title(result), "alice:pw:-:vp:1"));
    mmrl_result_free(result);
    CHECK_STATUS(mmrl_discover(instance, "https://login.example/v/2", &result), MMRL_OK);
    CHECK(str_eq(mmrl_result_title(result), "alice:pw:-:vp:1"));
    mmrl_result_free(result);
    CHECK(str_eq(login_log, "[login] Signing in as alice\n[login] 1: a warning\n[login] 2: a warning\n"));
    /* A host no adapter handles is left to mmrl_discover. */
    CHECK_STATUS(mmrl_initialize(instance, "https://nobody.example/"), MMRL_OK);
    mmrl_login_options_init(&login);
    login.struct_size = 0;
    CHECK_STATUS(mmrl_set_login(instance, &login), MMRL_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(mmrl_set_login(instance, NULL), MMRL_ERR_INVALID_ARGUMENT);
    mmrl_destroy(instance);

    /* A sign-in that fails stops the discovery with the adapter's message, and is tried again. */
    instance = login_instance("bad", "pw", NULL, NULL);
    CHECK_STATUS(mmrl_discover(instance, "https://login.example/v/3", &result), MMRL_ERR_ADAPTER);
    CHECK(str_eq(mmrl_last_error(instance), "[login] 3: Wrong password"));
    CHECK_STATUS(mmrl_initialize(instance, "https://login.example/v/4"), MMRL_ERR_ADAPTER);
    CHECK(str_eq(mmrl_last_error(instance), "[login] 4: Wrong password"));
    CHECK(str_eq(login_log, "[login] Signing in as bad\n[login] Signing in as bad\n"));
    mmrl_destroy(instance);

    /* The two-factor code is asked for when it wasn't given. */
    instance = login_instance("tfa", "pw", answer_777, &asked);
    CHECK_STATUS(mmrl_discover(instance, "https://login.example/v/5", &result), MMRL_OK);
    CHECK(str_eq(mmrl_result_title(result), "tfa:pw:777:vp:1"));
    CHECK(asked == 1);
    mmrl_result_free(result);
    mmrl_destroy(instance);
    instance = login_instance("tfa", "pw", NULL, NULL);
    CHECK_STATUS(mmrl_discover(instance, "https://login.example/v/6", &result), MMRL_ERR_ADAPTER);
    CHECK(strstr(mmrl_last_error(instance), "no prompt was given to mmrl_set_login") != NULL);
    mmrl_destroy(instance);

    /* With no login, the adapter is not asked to sign in. */
    instance = login_instance(NULL, NULL, NULL, NULL);
    CHECK_STATUS(mmrl_discover(instance, "https://login.example/v/7", &result), MMRL_OK);
    CHECK(str_eq(mmrl_result_title(result), "not signed in:vp:0"));
    mmrl_result_free(result);
    mmrl_destroy(instance);
}

static const char *cache_title(mmrl_instance *instance, const char *url, char *out, size_t size) {
    mmrl_result *result = NULL;
    out[0] = '\0';
    if (mmrl_discover(instance, url, &result) == MMRL_OK) {
        snprintf(out, size, "%s", mmrl_result_title(result) ? mmrl_result_title(result) : "(none)");
        mmrl_result_free(result);
    } else {
        snprintf(out, size, "error: %s", mmrl_last_error(instance));
    }
    return out;
}

/* mmrl_set_cache_dir and mmrl_remove_cache, with mmrl.cache_load and mmrl.cache_store (ABI 30). */
static void test_cache(void) {
    char title[512];
    int existed = -1;
    char dir[64], path[160];
    mmrl_instance *instance = create("adapters/cache", NULL, NULL, NULL);
    if (!instance) return;
    /* Its own folder, as the static and shared tests may run at once. */
    snprintf(dir, sizeof dir, "mmrl-test-cache-%d", (int)getpid());
    login_log[0] = '\0';
    mmrl_set_log(instance, collect_log, NULL);
    /* No cache by default: the default comes back and nothing is kept. */
    CHECK(str_eq(cache_title(instance, "https://cache.example/count", title, sizeof title), "0"));
    CHECK(str_eq(cache_title(instance, "https://cache.example/count", title, sizeof title), "0"));
    CHECK_STATUS(mmrl_remove_cache(instance, &existed), MMRL_ERR_INVALID_ARGUMENT);
    CHECK(str_eq(mmrl_last_error(instance), "Cache is disabled (Did you combine --no-cache-dir and --rm-cache-dir?)"));
    CHECK(existed == 0);

    CHECK_STATUS(mmrl_set_cache_dir(instance, dir), MMRL_OK);
    CHECK_STATUS(mmrl_remove_cache(instance, NULL), MMRL_OK);
    CHECK(str_eq(cache_title(instance, "https://cache.example/count", title, sizeof title), "0"));
    CHECK(str_eq(cache_title(instance, "https://cache.example/count", title, sizeof title), "1"));
    CHECK(str_eq(cache_title(instance, "https://cache.example/missing", title, sizeof title), "default"));
    /* Older than min_ver: nil, not the default. */
    CHECK(str_eq(cache_title(instance, "https://cache.example/old", title, sizeof title), "nil"));
    CHECK(str_eq(cache_title(instance, "https://cache.example/table", title, sizeof title),
                 "{\"list\": [1, \"two\", null], \"flag\": true}") ||
          str_eq(title, "{\"flag\": true, \"list\": [1, \"two\", null]}"));
    CHECK(strncmp(cache_title(instance, "https://cache.example/badsection", title, sizeof title), "error: ", 7) == 0);
    CHECK(strstr(title, "invalid section 'bad/section'") != NULL);
    {
        /* The file: the version and the data, in Python's json.dump layout; the key %-quoted with commas. */
        char text[256] = {0};
        FILE *f;
        snprintf(path, sizeof path, "%s/counter/runs.json", dir);
        f = fopen(path, "rb");
        CHECK(f != NULL);
        if (f) {
            size_t n = fread(text, 1, sizeof text - 1, f);
            text[n] = '\0';
            fclose(f);
        }
        CHECK(strstr(text, "{\"mmrl_version\": \"") == text);
        CHECK(strstr(text, "\", \"data\": 2}") != NULL);
        snprintf(path, sizeof path, "%s/things/a,20key,2Fwith,20,C3,BCnicode.json", dir);
        f = fopen(path, "rb");
        CHECK(f != NULL);
        if (f) fclose(f);
    }
    CHECK(strstr(login_log, "Saving counter.runs to cache\n") != NULL);
    CHECK(strstr(login_log, "Loading counter.runs from cache\n") != NULL);
    CHECK(strstr(login_log, "Discarding old cache from version ") != NULL);

    CHECK_STATUS(mmrl_remove_cache(instance, &existed), MMRL_OK);
    CHECK(existed == 1);
    CHECK_STATUS(mmrl_remove_cache(instance, &existed), MMRL_OK);
    CHECK(existed == 0);
    CHECK(str_eq(cache_title(instance, "https://cache.example/count", title, sizeof title), "0"));
    CHECK_STATUS(mmrl_remove_cache(instance, NULL), MMRL_OK);

    CHECK_STATUS(mmrl_set_cache_dir(instance, "somewhere-else"), MMRL_OK);
    CHECK_STATUS(mmrl_remove_cache(instance, &existed), MMRL_ERR_INVALID_ARGUMENT);
    CHECK(str_eq(mmrl_last_error(instance), "Not removing directory somewhere-else - this does not look like a cache dir"));
    CHECK_STATUS(mmrl_set_cache_dir(instance, NULL), MMRL_OK);
    CHECK(str_eq(cache_title(instance, "https://cache.example/count", title, sizeof title), "0"));
    CHECK_STATUS(mmrl_set_cache_dir(NULL, dir), MMRL_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(mmrl_remove_cache(NULL, &existed), MMRL_ERR_INVALID_ARGUMENT);
    mmrl_destroy(instance);
}

int main(void) {
    CHECK(mmrl_abi_version() == MMRL_ABI_VERSION);
    test_cache();
    test_example_adapter();
    test_without_fetch_callback();
    test_request_options();
    test_generic();
    test_manifests();
    test_local_urls();
    test_sandbox();
    test_limits_and_bad_results();
    test_response_size_limit();
    test_create_failures();
    test_variants();
    test_app_links();
    test_info_model();
    test_playlists();
    test_search();
    test_generic_embeds();
    test_format_selection();
    test_version();
    test_login();
    test_http_headers();
    test_browser_cookies();
    if (failures) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    puts("all discovery tests passed");
    return 0;
}
