/*
 * Discovery tests. Adapters and pages come from tests/fixtures; the fetch
 * callback serves local files, so no test touches the network.
 */
#include "mmrl/mmrl.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
        CHECK(str_eq(mmrl_result_media(r, 0)->format_id, "video-1"));
        CHECK(str_eq(mmrl_result_media(r, 2)->format_id, "audio-1"));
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

    r = generic(instance, "https://generic.example/media/song.mp3", "song.mp3", 1);
    if (r) CHECK(media_is(r, 0, MMRL_MEDIA_AUDIO, "https://generic.example/media/song.mp3", "http", "mp3", "audio/mpeg", 0, 0));
    mmrl_result_free(r);

    r = generic(instance, "https://generic.example/media/list.m3u8", "list.m3u8", 1);
    if (r) {
        CHECK(media_is(r, 0, MMRL_MEDIA_VIDEO, "https://generic.example/media/list.m3u8", "hls", "m3u8",
                       "application/vnd.apple.mpegurl", 0, 0));
    }
    mmrl_result_free(r);

    r = generic(instance, "https://generic.example/media/manifest.mpd", "manifest.mpd", 1);
    if (r) CHECK(str_eq(mmrl_result_media(r, 0)->protocol, "dash"));
    mmrl_result_free(r);

    r = generic(instance, "https://generic.example/media/photo.jpg", "photo.jpg", 1);
    if (r) CHECK(mmrl_result_media(r, 0)->kind == MMRL_MEDIA_IMAGE);
    mmrl_result_free(r);

    r = NULL;
    CHECK_STATUS(mmrl_discover(instance, "https://generic.example/nothing", &r), MMRL_ERR_UNSUPPORTED);
    CHECK(strstr(mmrl_last_error(instance), "generic discovery found no media") != NULL);
    CHECK_STATUS(mmrl_discover(instance, "https://generic.example/media/notes.txt", &r), MMRL_ERR_UNSUPPORTED);
    CHECK_STATUS(mmrl_discover(instance, "https://generic.example/missing", &r), MMRL_ERR_FETCH);
    CHECK(strstr(mmrl_last_error(instance), "HTTP 404") != NULL);
    CHECK(r == NULL);

    /* Hosts an adapter lists still go to that adapter. */
    CHECK_STATUS(mmrl_discover(instance, "https://video.example.com/watch/42", &r), MMRL_OK);
    CHECK(r && str_eq(mmrl_result_adapter(r), "example-video"));
    mmrl_result_free(r);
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
    CHECK_STATUS(mmrl_discover(instance, "https://dup.example.com/", &result), MMRL_ERR_INVALID_RESULT);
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

int main(void) {
    CHECK(mmrl_abi_version() == MMRL_ABI_VERSION);
    test_example_adapter();
    test_without_fetch_callback();
    test_request_options();
    test_generic();
    test_sandbox();
    test_limits_and_bad_results();
    test_response_size_limit();
    test_create_failures();
    if (failures) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    puts("all discovery tests passed");
    return 0;
}
