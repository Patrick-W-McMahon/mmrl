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
    mmrl_instance *instance = create("adapters/good", serve_fixture, &calls, NULL);
    mmrl_result *result = NULL;
    const mmrl_media *m;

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

    mmrl_config_init(&config);
    config.adapter_dir = "relative/adapters";
    CHECK_STATUS(mmrl_create(&config, &instance), MMRL_ERR_INVALID_ARGUMENT);
    config.adapter_dir = NULL;
    CHECK_STATUS(mmrl_create(&config, &instance), MMRL_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(mmrl_create(NULL, &instance), MMRL_ERR_INVALID_ARGUMENT);
    config.struct_size = 0;
    CHECK_STATUS(mmrl_create(&config, &instance), MMRL_ERR_INVALID_ARGUMENT);
}

int main(void) {
    CHECK(mmrl_abi_version() == MMRL_ABI_VERSION);
    test_example_adapter();
    test_without_fetch_callback();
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
