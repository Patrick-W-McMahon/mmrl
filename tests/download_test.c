/*
 * Download tests. A fake server in the fetch callback serves the media for
 * tests/fixtures/adapters/downloads, with ranges, failures and dropped
 * connections on request, so no test touches the network.
 */
#include "mmrl/mmrl.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <sys/stat.h>
#endif

#ifndef MMRL_TEST_FIXTURES
#error "MMRL_TEST_FIXTURES must point at tests/fixtures"
#endif
#ifndef MMRL_TEST_OUTPUT
#error "MMRL_TEST_OUTPUT must name a folder the test may write to"
#endif

static int failures = 0;

#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (!(cond)) {                                                               \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                              \
        }                                                                            \
    } while (0)

#define CHECK_STATUS(expr, expected)                                                         \
    do {                                                                                     \
        mmrl_status got_ = (expr);                                                           \
        if (got_ != (expected)) {                                                            \
            fprintf(stderr, "%s:%d: %s returned %s, expected %s (%s)\n", __FILE__, __LINE__, \
                    #expr, mmrl_status_string(got_), mmrl_status_string(expected),          \
                    instance ? mmrl_last_error(instance) : "");                              \
            ++failures;                                                                      \
        }                                                                                    \
    } while (0)

/* ---- Files ---- */

typedef struct buffer {
    unsigned char *data;
    size_t size;
} buffer;

static buffer read_file(const char *path) {
    buffer b = {NULL, 0};
    FILE *f = fopen(path, "rb");
    long n;
    if (!f) return b;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    b.data = (unsigned char *)malloc(n > 0 ? (size_t)n : 1);
    if (b.data) b.size = fread(b.data, 1, (size_t)n, f);
    fclose(f);
    return b;
}

static buffer read_fixture(const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/downloads/%s", MMRL_TEST_FIXTURES, name);
    return read_file(path);
}

static int file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

/* Compares two paths, taking / and \\ as the same, since Windows writes its own separator. */
static int same_path(const char *a, const char *b) {
    if (!a || !b) return 0;
    for (; *a && *b; ++a, ++b) {
        int sa = *a == '/' || *a == '\\', sb = *b == '/' || *b == '\\';
        if (sa != sb || (!sa && *a != *b)) return 0;
    }
    return *a == *b;
}

static void out_path(char *out, size_t size, const char *name) { snprintf(out, size, "%s/%s", MMRL_TEST_OUTPUT, name); }

static void remove_outputs(const char *name) {
    char path[1024];
    char extra[1100];
    out_path(path, sizeof path, name);
    remove(path);
    snprintf(extra, sizeof extra, "%s.part", path);
    remove(extra);
    snprintf(extra, sizeof extra, "%s.ytdl", path);
    remove(extra);
}

static void write_bytes(const char *path, const unsigned char *data, size_t size) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(data, 1, size, f);
    fclose(f);
}

/* ---- The fake server ---- */

#define BIG_SIZE 200000u

static unsigned char big[BIG_SIZE];

typedef struct server {
    int requests;
    int fail_first;          /* flaky.bin: answer 503 this many times. */
    int cut_done;            /* cut.bin: the first answer stops halfway. */
    char last_range[128];    /* The Range header of the last request, or "". */
    char ranges[16][64];     /* The first 16 Range headers, for chunk checks. */
    int key_requests;
    int fragment_requests[8]; /* DASH 0..3 and ISM 4..5. */
} server;

static server srv;

/* Real media that ffmpeg makes at the start, when it is installed, for the post-processing tests. */
typedef struct real_file {
    const char *name;
    const char *ffmpeg_args;
    buffer data;
} real_file;

#define REAL_MEDIA_COUNT 5
static real_file real_media[REAL_MEDIA_COUNT] = {
    {"real-video.mp4", "-f lavfi -i testsrc=duration=1:size=160x120:rate=10 -c:v mpeg4 -an", {NULL, 0}},
    {"real-audio.m4a", "-f lavfi -i sine=frequency=440:duration=1 -c:a aac -vn", {NULL, 0}},
    {"real-av.mp4",
     "-f lavfi -i testsrc=duration=1:size=160x120:rate=10 -f lavfi -i sine=frequency=440:duration=1 -c:v mpeg4 -c:a aac "
     "-shortest",
     {NULL, 0}},
    {"real-thumb.png", "-f lavfi -i testsrc=size=64x48 -frames:v 1", {NULL, 0}},
    {"real-long.mp4",
     "-f lavfi -i testsrc=duration=4:size=160x120:rate=10 -f lavfi -i sine=frequency=440:duration=4 -c:v mpeg4 -g 5 -c:a aac "
     "-shortest",
     {NULL, 0}},
};

static const char kSubtitle[] = "1\n00:00:00,000 --> 00:00:00,900\nHello from mmrl\n\n";

static void reset_server(void) { memset(&srv, 0, sizeof srv); }

static const char *request_header(const mmrl_fetch_sink *sink, const char *name) {
    size_t i, n = mmrl_fetch_sink_request_header_count(sink);
    for (i = 0; i < n; ++i) {
        if (strcmp(mmrl_fetch_sink_request_header_name(sink, i), name) == 0) return mmrl_fetch_sink_request_header_value(sink, i);
    }
    return NULL;
}

/* Sends data[start..end) in pieces, so progress is reported along the way. */
static mmrl_status send_body(mmrl_fetch_sink *sink, const unsigned char *data, size_t start, size_t end) {
    while (start < end) {
        size_t n = end - start < 8192 ? end - start : 8192;
        mmrl_status s = mmrl_fetch_sink_write(sink, data + start, n);
        if (s != MMRL_OK) return s;
        start += n;
    }
    return MMRL_OK;
}

/* Answers with data, honouring "Range: bytes=a-b" unless ranges is 0. */
static mmrl_status serve(mmrl_fetch_sink *sink, const unsigned char *data, size_t size, int ranges) {
    const char *range = request_header(sink, "Range");
    char value[128];
    unsigned long a = 0, b = 0;
    if (ranges && range) {
        int fields = sscanf(range, "bytes=%lu-%lu", &a, &b);
        if (fields < 1) return MMRL_ERR_FETCH;
        if (fields == 1 || b >= size) b = size ? (unsigned long)size - 1 : 0;
        if (a >= size) {
            snprintf(value, sizeof value, "bytes */%lu", (unsigned long)size);
            mmrl_fetch_sink_set_status(sink, 416);
            mmrl_fetch_sink_add_header(sink, "Content-Range", value);
            return MMRL_OK;
        }
        mmrl_fetch_sink_set_status(sink, 206);
        snprintf(value, sizeof value, "bytes %lu-%lu/%lu", a, b, (unsigned long)size);
        mmrl_fetch_sink_add_header(sink, "Content-Range", value);
        snprintf(value, sizeof value, "%lu", b - a + 1);
        mmrl_fetch_sink_add_header(sink, "Content-Length", value);
        return send_body(sink, data, a, (size_t)b + 1);
    }
    mmrl_fetch_sink_set_status(sink, 200);
    snprintf(value, sizeof value, "%lu", (unsigned long)size);
    mmrl_fetch_sink_add_header(sink, "Content-Length", value);
    return send_body(sink, data, 0, size);
}

static mmrl_status serve_fixture(mmrl_fetch_sink *sink, const char *name) {
    buffer b = read_fixture(name);
    mmrl_status s;
    if (!b.data) {
        mmrl_fetch_sink_set_status(sink, 404);
        return MMRL_OK;
    }
    s = serve(sink, b.data, b.size, 1);
    free(b.data);
    return s;
}

/* With concurrent_fragments, the library calls the fetch callback from several threads, so requests are served one at a time. */
#ifdef _WIN32
static CRITICAL_SECTION fetch_lock;
static void init_fetch_lock(void) { InitializeCriticalSection(&fetch_lock); }
static void lock_fetch(void) { EnterCriticalSection(&fetch_lock); }
static void unlock_fetch(void) { LeaveCriticalSection(&fetch_lock); }
#else
static pthread_mutex_t fetch_lock = PTHREAD_MUTEX_INITIALIZER;
static void init_fetch_lock(void) {}
static void lock_fetch(void) { pthread_mutex_lock(&fetch_lock); }
static void unlock_fetch(void) { pthread_mutex_unlock(&fetch_lock); }
#endif

static mmrl_status serve_request(void *user_data, const char *url, mmrl_fetch_sink *sink);

static mmrl_status fake_fetch(void *user_data, const char *url, mmrl_fetch_sink *sink) {
    mmrl_status s;
    lock_fetch();
    s = serve_request(user_data, url, sink);
    unlock_fetch();
    return s;
}

static mmrl_status serve_request(void *user_data, const char *url, mmrl_fetch_sink *sink) {
    const char *path;
    const char *range = request_header(sink, "Range");
    (void)user_data;
    if (strncmp(url, "https://dl.example/", 19) != 0) return MMRL_ERR_FETCH;
    path = url + 19;
    if (srv.requests < 16) snprintf(srv.ranges[srv.requests], sizeof srv.ranges[0], "%s", range ? range : "");
    ++srv.requests;
    snprintf(srv.last_range, sizeof srv.last_range, "%s", range ? range : "");

    if (strcmp(path, "files/http.bin") == 0) return serve(sink, big, BIG_SIZE, 1);
    if (strcmp(path, "files/flaky.bin") == 0) {
        if (srv.fail_first > 0) {
            --srv.fail_first;
            mmrl_fetch_sink_set_status(sink, 503);
            return MMRL_OK;
        }
        return serve(sink, big, BIG_SIZE, 1);
    }
    if (strcmp(path, "files/cut.bin") == 0) {
        if (!srv.cut_done) {
            srv.cut_done = 1;
            mmrl_fetch_sink_set_status(sink, 200);
            mmrl_fetch_sink_add_header(sink, "Content-Length", "200000");
            send_body(sink, big, 0, 50000);
            mmrl_fetch_sink_set_error(sink, "connection reset");
            return MMRL_ERR_FETCH;
        }
        return serve(sink, big, BIG_SIZE, 1);
    }
    if (strcmp(path, "files/norange.bin") == 0) return serve(sink, big, BIG_SIZE, 0);
    if (strcmp(path, "files/empty.bin") == 0) return serve(sink, big, 0, 1);
    if (strncmp(path, "files/real-", 11) == 0) {
        int i;
        for (i = 0; i < REAL_MEDIA_COUNT; ++i) {
            if (strcmp(path + 6, real_media[i].name) == 0 && real_media[i].data.data) {
                return serve(sink, real_media[i].data.data, real_media[i].data.size, 1);
            }
        }
        mmrl_fetch_sink_set_status(sink, 404);
        return MMRL_OK;
    }
    if (strcmp(path, "files/sub.en.srt") == 0) return serve(sink, (const unsigned char *)kSubtitle, strlen(kSubtitle), 1);
    if (strcmp(path, "files/video.bin") == 0) return serve(sink, big, 3000, 1);
    if (strcmp(path, "files/audio.bin") == 0) return serve(sink, big + 3000, 2000, 1);

    if (strcmp(path, "hls/media.m3u8") == 0) return serve_fixture(sink, "media.m3u8");
    if (strcmp(path, "hls/sample-aes.m3u8") == 0) return serve_fixture(sink, "sample-aes.m3u8");
    if (strcmp(path, "hls/key.bin") == 0) {
        ++srv.key_requests;
        return serve_fixture(sink, "key.bin");
    }
    if (strncmp(path, "hls/seg", 7) == 0) return serve_fixture(sink, path + 4);

    if (strncmp(path, "dash/", 5) == 0) {
        static const char *const names[] = {"init.mp4", "1.m4s", "2.m4s", "3.m4s"};
        static const char *const bodies[] = {"[init]", "[fragment one]", "[fragment two]", "[fragment three]"};
        int i;
        for (i = 0; i < 4; ++i) {
            if (strcmp(path + 5, names[i]) == 0) {
                ++srv.fragment_requests[i];
                return serve(sink, (const unsigned char *)bodies[i], strlen(bodies[i]), 1);
            }
        }
        mmrl_fetch_sink_set_status(sink, 404);
        return MMRL_OK;
    }
    if (strcmp(path, "mhtml/0.jpg") == 0) return serve(sink, (const unsigned char *)"\xFF\xD8\xFFimg0", 7, 1);
    if (strcmp(path, "mhtml/1.png") == 0) return serve(sink, (const unsigned char *)"\x89PNGimg1", 8, 1);
    if (strcmp(path, "ism/v.ism/QualityLevels(1000000)/Fragments(video=0)") == 0) {
        ++srv.fragment_requests[4];
        return serve_fixture(sink, "ism1.bin");
    }
    if (strcmp(path, "ism/v.ism/QualityLevels(1000000)/Fragments(video=20000000)") == 0) {
        ++srv.fragment_requests[5];
        return serve_fixture(sink, "ism2.bin");
    }
    mmrl_fetch_sink_set_status(sink, 404);
    return MMRL_OK;
}

/* ---- Helpers ---- */

static mmrl_instance *instance = NULL;

static mmrl_selection *select_case(const char *name) {
    char url[256];
    mmrl_result *result = NULL;
    mmrl_selection *selection = NULL;
    snprintf(url, sizeof url, "https://dl.example/watch/%s", name);
    CHECK_STATUS(mmrl_discover(instance, url, &result), MMRL_OK);
    if (!result) return NULL;
    if (strcmp(name, "mhtml") == 0) {
        /* A storyboard is never picked by default, as in yt-dlp: it is asked for by its id. */
        mmrl_select_options so;
        mmrl_select_options_init(&so);
        so.format = "sb0";
        CHECK_STATUS(mmrl_select_formats(instance, result, NULL, &selection), MMRL_ERR_NO_FORMAT);
        if (selection) mmrl_selection_free(selection);
        selection = NULL;
        CHECK_STATUS(mmrl_select_formats(instance, result, &so, &selection), MMRL_OK);
        mmrl_result_free(result);
        return selection;
    }
    CHECK_STATUS(mmrl_select_formats(instance, result, NULL, &selection), MMRL_OK);
    mmrl_result_free(result);
    return selection;
}

typedef struct progress_log {
    int calls;
    int finished;
    int already;
    int cancel_at;            /* Stop on this call (1-based); 0: never. */
    int cancel_at_fragment;   /* Stop once this many fragments are done; 0: never. */
    unsigned long long last_total;
    unsigned long long last_downloaded;
    size_t last_fragment_count;
} progress_log;

static int on_progress(void *user_data, const mmrl_progress *p) {
    progress_log *log = (progress_log *)user_data;
    ++log->calls;
    CHECK(p->struct_size == sizeof *p);
    CHECK(p->filename != NULL);
    if (p->status == MMRL_PROGRESS_FINISHED) ++log->finished;
    if (p->status == MMRL_PROGRESS_ALREADY_DOWNLOADED) ++log->already;
    log->last_total = p->total_bytes;
    log->last_downloaded = p->downloaded_bytes;
    log->last_fragment_count = p->fragment_count;
    if (log->cancel_at && log->calls == log->cancel_at) return 1;
    if (log->cancel_at_fragment && p->status == MMRL_PROGRESS_DOWNLOADING &&
        p->fragment_index >= (size_t)log->cancel_at_fragment) {
        return 1;
    }
    return 0;
}

static void options_for(mmrl_download_options *o, progress_log *log) {
    mmrl_download_options_init(o);
    o->output_dir = MMRL_TEST_OUTPUT;
    o->progress = on_progress;
    o->progress_user_data = log;
}

static mmrl_status download_with(const char *name, unsigned select_flags, mmrl_download_options *o, mmrl_download **out) {
    char url[256];
    mmrl_result *result = NULL;
    mmrl_selection *selection = NULL;
    mmrl_select_options so;
    mmrl_status s;
    *out = NULL;
    snprintf(url, sizeof url, "https://dl.example/watch/%s", name);
    CHECK_STATUS(mmrl_discover(instance, url, &result), MMRL_OK);
    if (!result) return MMRL_ERR_INTERNAL;
    mmrl_select_options_init(&so);
    so.flags = select_flags;
    CHECK_STATUS(mmrl_select_formats(instance, result, &so, &selection), MMRL_OK);
    mmrl_result_free(result);
    if (!selection) return MMRL_ERR_INTERNAL;
    s = mmrl_download_selection(instance, selection, 0, o, out);
    mmrl_selection_free(selection);
    return s;
}

static mmrl_status download(const char *name, mmrl_download_options *o, mmrl_download **out) {
    mmrl_selection *selection = select_case(name);
    mmrl_status s;
    *out = NULL;
    if (!selection) return MMRL_ERR_INTERNAL;
    s = mmrl_download_selection(instance, selection, 0, o, out);
    mmrl_selection_free(selection);
    return s;
}

static int same_file(const char *name, const unsigned char *data, size_t size) {
    char path[1024];
    buffer b;
    int same;
    out_path(path, sizeof path, name);
    b = read_file(path);
    same = b.data && b.size == size && memcmp(b.data, data, size) == 0;
    if (!same) fprintf(stderr, "%s: %lu bytes, expected %lu\n", name, (unsigned long)b.size, (unsigned long)size);
    free(b.data);
    return same;
}

#ifdef _WIN32
#define NULL_DEVICE "NUL"
#define popen _popen
#define pclose _pclose
#else
#define NULL_DEVICE "/dev/null"
#endif

static int have_ffmpeg = 0;

/* Makes real_media with ffmpeg. Leaves have_ffmpeg 0 when ffmpeg or ffprobe can't be run. */
static void make_real_media(void) {
    int i;
    char cmd[2048], path[1024];
    if (system("ffmpeg -version >" NULL_DEVICE " 2>&1") != 0 || system("ffprobe -version >" NULL_DEVICE " 2>&1") != 0) {
        printf("ffmpeg or ffprobe is not installed: skipping the post-processing runs\n");
        return;
    }
    for (i = 0; i < REAL_MEDIA_COUNT; ++i) {
        out_path(path, sizeof path, real_media[i].name);
        snprintf(cmd, sizeof cmd, "ffmpeg -y -loglevel error %s \"%s\"", real_media[i].ffmpeg_args, path);
        if (system(cmd) != 0) {
            printf("ffmpeg could not make %s: skipping the post-processing runs\n", real_media[i].name);
            return;
        }
        real_media[i].data = read_file(path);
        remove(path);
        if (!real_media[i].data.data) return;
    }
    have_ffmpeg = 1;
}

/* What ffprobe says about a file, one line per answer, e.g. "video\naudio\n". */
static void probe(const char *path, const char *entries, char *out, size_t size) {
    char cmd[2048];
    FILE *p;
    size_t n = 0;
    snprintf(cmd, sizeof cmd, "ffprobe -v error -show_entries %s -of default=nw=1:nk=1 \"%s\"", entries, path);
    out[0] = '\0';
    p = popen(cmd, "r");
    if (!p) return;
    while (n + 1 < size) {
        int c = fgetc(p);
        if (c == EOF) break;
        if (c != '\r') out[n++] = (char)c;
    }
    out[n] = '\0';
    pclose(p);
}

/* ---- Tests ---- */

static void test_filename(void) {
    mmrl_selection *selection = select_case("http");
    mmrl_download_options o;
    char *name = NULL;
    char expected[1024];
    if (!selection) return;
    mmrl_download_options_init(&o);
    CHECK(o.retries == 10 && o.fragment_retries == 10 && o.stall_timeout_ms == 20000);
    CHECK_STATUS(mmrl_prepare_filename(instance, selection, 0, NULL, &name), MMRL_OK);
    CHECK(name && strcmp(name, "Clip http [http].mp4") == 0);
    mmrl_free_string(name);
    o.output_dir = MMRL_TEST_OUTPUT;
    o.output_template = "%(id)s/%(title)s.%(ext)s";
    CHECK_STATUS(mmrl_prepare_filename(instance, selection, 0, &o, &name), MMRL_OK);
    out_path(expected, sizeof expected, "http/Clip http.mp4");
    CHECK(same_path(name, expected));
    mmrl_free_string(name);
    o.output_template = "-";
    CHECK_STATUS(mmrl_prepare_filename(instance, selection, 0, &o, &name), MMRL_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(mmrl_prepare_filename(instance, selection, 5, NULL, &name), MMRL_ERR_INVALID_ARGUMENT);
    mmrl_selection_free(selection);
}

static void test_http(void) {
    const char *file = "Clip http [http].mp4";
    mmrl_download_options o;
    progress_log log;
    mmrl_download *d = NULL;
    char path[1024];

    remove_outputs(file);
    reset_server();
    memset(&log, 0, sizeof log);
    options_for(&o, &log);
    CHECK_STATUS(download("http", &o, &d), MMRL_OK);
    CHECK(same_file(file, big, BIG_SIZE));
    CHECK(log.finished == 1 && log.calls >= 2);
    CHECK(log.last_total == BIG_SIZE && log.last_downloaded == BIG_SIZE);
    CHECK(srv.requests == 1 && srv.last_range[0] == '\0');
    out_path(path, sizeof path, file);
    CHECK(d && same_path(mmrl_download_filename(d), path));
    CHECK(mmrl_download_file_count(d) == 1 && same_path(mmrl_download_file(d, 0), path));
    CHECK(mmrl_download_file(d, 1) == NULL && !mmrl_download_needs_merge(d));
    mmrl_download_free(d);
    strcat(path, ".part");
    CHECK(!file_exists(path));

    /* There already: nothing is fetched. */
    reset_server();
    memset(&log, 0, sizeof log);
    CHECK_STATUS(download("http", &o, &d), MMRL_OK);
    CHECK(srv.requests == 0 && log.already == 1);
    mmrl_download_free(d);

    /* --force-overwrites fetches it again. */
    o.flags = MMRL_DOWNLOAD_FORCE_OVERWRITES;
    CHECK_STATUS(download("http", &o, &d), MMRL_OK);
    CHECK(srv.requests == 1 && same_file(file, big, BIG_SIZE));
    mmrl_download_free(d);

    /* --no-part writes straight to the final name. */
    remove_outputs(file);
    o.flags = MMRL_DOWNLOAD_NO_PART;
    CHECK_STATUS(download("http", &o, &d), MMRL_OK);
    CHECK(same_file(file, big, BIG_SIZE));
    mmrl_download_free(d);
}

static void test_resume_and_cancel(void) {
    const char *file = "Clip http [http].mp4";
    mmrl_download_options o;
    progress_log log;
    mmrl_download *d = NULL;
    char part[1024];

    /* A partial file is continued with a range request. */
    remove_outputs(file);
    out_path(part, sizeof part, "Clip http [http].mp4.part");
    write_bytes(part, big, 1000);
    reset_server();
    memset(&log, 0, sizeof log);
    options_for(&o, &log);
    CHECK_STATUS(download("http", &o, &d), MMRL_OK);
    CHECK(strcmp(srv.last_range, "bytes=1000-") == 0);
    CHECK(same_file(file, big, BIG_SIZE));
    mmrl_download_free(d);

    /* --no-continue starts it again. */
    remove_outputs(file);
    write_bytes(part, big, 1000);
    reset_server();
    o.flags = MMRL_DOWNLOAD_NO_CONTINUE;
    CHECK_STATUS(download("http", &o, &d), MMRL_OK);
    CHECK(srv.last_range[0] == '\0' && same_file(file, big, BIG_SIZE));
    mmrl_download_free(d);

    /* Stopping from the callback leaves the part file; the next call finishes it. */
    remove_outputs(file);
    reset_server();
    memset(&log, 0, sizeof log);
    options_for(&o, &log);
    log.cancel_at = 1;
    CHECK_STATUS(download("http", &o, &d), MMRL_ERR_CANCELLED);
    CHECK(d == NULL && file_exists(part));
    log.cancel_at = 0;
    CHECK_STATUS(download("http", &o, &d), MMRL_OK);
    CHECK(strncmp(srv.last_range, "bytes=", 6) == 0);
    CHECK(same_file(file, big, BIG_SIZE));
    mmrl_download_free(d);
}

static int file_exists_out(const char *name) {
    char path[1024];
    out_path(path, sizeof path, name);
    return file_exists(path);
}

static void test_failures(void) {
    mmrl_download_options o;
    progress_log log;
    mmrl_download *d = NULL;

    memset(&log, 0, sizeof log);
    options_for(&o, &log);

    /* Server errors are retried. */
    remove_outputs("Clip flaky [flaky].mp4");
    reset_server();
    srv.fail_first = 2;
    CHECK_STATUS(download("flaky", &o, &d), MMRL_OK);
    CHECK(srv.requests == 3 && same_file("Clip flaky [flaky].mp4", big, BIG_SIZE));
    mmrl_download_free(d);

    remove_outputs("Clip flaky [flaky].mp4");
    reset_server();
    srv.fail_first = 2;
    o.retries = 1;
    /* yt-dlp's downloader gives up with its own message ("... Giving up after 1 retries"). */
    CHECK_STATUS(download("flaky", &o, &d), MMRL_ERR_DOWNLOAD);
    o.retries = 10;

    /* A dropped connection is resumed where it stopped. */
    remove_outputs("Clip cut [cut].mp4");
    reset_server();
    CHECK_STATUS(download("cut", &o, &d), MMRL_OK);
    CHECK(strcmp(srv.last_range, "bytes=50000-") == 0);
    CHECK(same_file("Clip cut [cut].mp4", big, BIG_SIZE));
    mmrl_download_free(d);

    /* A server that ignores ranges: the partial file is written again from the start. */
    {
        char part[1024];
        remove_outputs("Clip norange [norange].mp4");
        out_path(part, sizeof part, "Clip norange [norange].mp4.part");
        write_bytes(part, (const unsigned char *)"junk", 4);
        reset_server();
        CHECK_STATUS(download("norange", &o, &d), MMRL_OK);
        CHECK(same_file("Clip norange [norange].mp4", big, BIG_SIZE));
        mmrl_download_free(d);
    }

    /* Chunks: one range request per piece; the last stops at the size the server gave. */
    remove_outputs("Clip http [http].mp4");
    reset_server();
    o.http_chunk_size = 65536;
    CHECK_STATUS(download("http", &o, &d), MMRL_OK);
    CHECK(srv.requests == 4);
    CHECK(strcmp(srv.ranges[0], "bytes=0-65535") == 0 && strcmp(srv.ranges[3], "bytes=196608-199999") == 0);
    CHECK(same_file("Clip http [http].mp4", big, BIG_SIZE));
    mmrl_download_free(d);
    o.http_chunk_size = 0;

    /* Not found, empty, too large, too small. */
    reset_server();
    CHECK_STATUS(download("missing", &o, &d), MMRL_ERR_FETCH);
    CHECK(srv.requests == 1);
    remove_outputs("Clip empty [empty].mp4");
    CHECK_STATUS(download("empty", &o, &d), MMRL_OK);
    CHECK(same_file("Clip empty [empty].mp4", big, 0));
    mmrl_download_free(d);
    remove_outputs("Clip http [http].mp4");
    /* As yt-dlp's downloader, a file outside the size limits is given up on with no error and no file. */
    o.max_filesize = 1000;
    CHECK_STATUS(download("http", &o, &d), MMRL_OK);
    CHECK(mmrl_download_aborted(d) == 1 && mmrl_download_file_count(d) == 0);
    CHECK(!file_exists_out("Clip http [http].mp4") && !file_exists_out("Clip http [http].mp4.part"));
    mmrl_download_free(d);
    o.max_filesize = 0;
    o.min_filesize = BIG_SIZE + 1;
    CHECK_STATUS(download("http", &o, &d), MMRL_OK);
    CHECK(mmrl_download_aborted(d) == 1);
    mmrl_download_free(d);
    o.min_filesize = 0;
    CHECK_STATUS(download("http", &o, &d), MMRL_OK);
    CHECK(mmrl_download_aborted(d) == 0);
    mmrl_download_free(d);
}

static void test_merge(void) {
    mmrl_selection *selection = select_case("merge");
    mmrl_download_options o;
    progress_log log;
    mmrl_download *d = NULL;
    const char *ids;
    char video[256], audio[256], vname[512], aname[512], path[1024];
    if (!selection) return;
    ids = mmrl_selection_format_id(selection, 0);
    CHECK(ids && strchr(ids, '+'));
    if (!ids || !strchr(ids, '+')) {
        mmrl_selection_free(selection);
        return;
    }
    snprintf(video, sizeof video, "%.*s", (int)(strchr(ids, '+') - ids), ids);
    snprintf(audio, sizeof audio, "%s", strchr(ids, '+') + 1);
    snprintf(vname, sizeof vname, "Clip merge [merge].f%s.mp4", video);
    snprintf(aname, sizeof aname, "Clip merge [merge].f%s.m4a", audio);
    remove_outputs(vname);
    remove_outputs(aname);
    reset_server();
    memset(&log, 0, sizeof log);
    options_for(&o, &log);
    CHECK_STATUS(mmrl_download_selection(instance, selection, 0, &o, &d), MMRL_OK);
    CHECK(d && mmrl_download_needs_merge(d) && mmrl_download_file_count(d) == 2);
    out_path(path, sizeof path, "Clip merge [merge].mp4");
    CHECK(d && same_path(mmrl_download_filename(d), path));
    out_path(path, sizeof path, vname);
    CHECK(d && same_path(mmrl_download_file(d, 0), path));
    CHECK(same_file(vname, big, 3000) && same_file(aname, big + 3000, 2000));
    CHECK(log.finished == 2);
    mmrl_download_free(d);
    mmrl_selection_free(selection);
}

static void test_hls(void) {
    const char *file = "Clip hls [hls].mp4";
    buffer expected = read_fixture("hls-expected.bin");
    mmrl_download_options o;
    progress_log log;
    mmrl_download *d = NULL;
    char path[1024];

    remove_outputs(file);
    reset_server();
    memset(&log, 0, sizeof log);
    options_for(&o, &log);
    CHECK_STATUS(download("hls", &o, &d), MMRL_OK);
    CHECK(expected.data && same_file(file, expected.data, expected.size));
    CHECK(srv.key_requests == 1); /* Both encrypted segments share one key. */
    CHECK(log.finished == 1 && log.last_fragment_count == 3);
    mmrl_download_free(d);
    out_path(path, sizeof path, "Clip hls [hls].mp4.ytdl");
    CHECK(!file_exists(path));
    free(expected.data);

    remove_outputs("Clip sample-aes [sample-aes].mp4");
    CHECK_STATUS(download("sample-aes", &o, &d), MMRL_ERR_UNSUPPORTED);
}

static void test_dash(void) {
    const char *file = "Clip dash [dash].mp4";
    const char *all = "[init][fragment one][fragment two][fragment three]";
    mmrl_download_options o;
    progress_log log;
    mmrl_download *d = NULL;
    char state[1024];

    remove_outputs(file);
    reset_server();
    memset(&log, 0, sizeof log);
    options_for(&o, &log);
    CHECK_STATUS(download("dash", &o, &d), MMRL_OK);
    CHECK(same_file(file, (const unsigned char *)all, strlen(all)));
    mmrl_download_free(d);

    /* Stopped after two fragments, the next call fetches only the other two. */
    remove_outputs(file);
    reset_server();
    memset(&log, 0, sizeof log);
    log.cancel_at_fragment = 2;
    CHECK_STATUS(download("dash", &o, &d), MMRL_ERR_CANCELLED);
    out_path(state, sizeof state, "Clip dash [dash].mp4.ytdl");
    CHECK(file_exists(state));
    log.cancel_at_fragment = 0;
    CHECK_STATUS(download("dash", &o, &d), MMRL_OK);
    CHECK(srv.fragment_requests[0] == 1 && srv.fragment_requests[1] == 1);
    CHECK(srv.fragment_requests[2] == 1 && srv.fragment_requests[3] == 1);
    CHECK(same_file(file, (const unsigned char *)all, strlen(all)));
    CHECK(!file_exists(state));
    mmrl_download_free(d);

    /* A missing fragment is skipped, unless asked to stop. */
    remove_outputs("Clip dash-gap [dash-gap].mp4");
    o.fragment_retries = 1;
    CHECK_STATUS(download("dash-gap", &o, &d), MMRL_OK);
    CHECK(same_file("Clip dash-gap [dash-gap].mp4", (const unsigned char *)"[init][fragment two]", 20));
    mmrl_download_free(d);
    remove_outputs("Clip dash-gap [dash-gap].mp4");
    o.flags = MMRL_DOWNLOAD_ABORT_ON_UNAVAILABLE_FRAGMENT;
    CHECK_STATUS(download("dash-gap", &o, &d), MMRL_ERR_DOWNLOAD);
}

/* A storyboard: its images in one MHTML document, as yt-dlp's MhtmlFD writes it; a missing image is skipped. */
static int contains(const buffer *b, const char *text, size_t len) {
    size_t i;
    if (!b->data || len > b->size) return 0;
    for (i = 0; i + len <= b->size; ++i) {
        if (memcmp(b->data + i, text, len) == 0) return 1;
    }
    return 0;
}

static void test_mhtml(void) {
    const char *file = "Clip mhtml [mhtml].mhtml";
    mmrl_download_options o;
    progress_log log;
    mmrl_download *d = NULL;
    char path[1024], boundary[64], expect[4096];
    buffer b;
    const char *at;
    size_t n = 0;

    remove_outputs(file);
    reset_server();
    memset(&log, 0, sizeof log);
    options_for(&o, &log);
    o.fragment_retries = 1;
    CHECK_STATUS(download("mhtml", &o, &d), MMRL_OK);
    mmrl_download_free(d);
    out_path(path, sizeof path, file);
    b = read_file(path);
    CHECK(b.data != NULL);
    if (!b.data) return;
    CHECK(b.size > 17 && memcmp(b.data, "MIME-Version: 1.0\r\n", 19) == 0);
    at = strstr((const char *)b.data, "boundary=\"");
    CHECK(at != NULL);
    if (!at) {
        free(b.data);
        return;
    }
    at += 10;
    while (n < 32 && at[n] && at[n] != '"') boundary[n] = at[n], ++n;
    boundary[n] = '\0';
    CHECK(n == 32);
#define HAS(s) CHECK(contains(&b, (s), strlen(s)))
    HAS("Subject: =?utf-8?Q?Clip_mhtml?=\r\n");
    HAS("X.mmrl.Origin: https://dl.example/watch/mhtml\r\n");
    HAS("<title>Clip mhtml</title>");
    snprintf(expect, sizeof expect,
             "<figure><figcaption>Slide #1: 00:00:00,000 \xE2\x80\x93 00:00:02,500 (duration: 2.500)</figcaption>"
             "<img src=\"cid:0.%s@mmrl.invalid\"></figure><figure><figcaption>Slide #2: 00:00:02,500 \xE2\x80\x93 00:00:04,000 "
             "(duration: 1.500)</figcaption><img src=\"cid:1.%s@mmrl.invalid\"></figure><figure><figcaption>Slide #3: "
             "00:00:04,000 \xE2\x80\x93 00:00:05,000 (duration: 1.000)</figcaption><img src=\"cid:2.%s@mmrl.invalid\"></figure>",
             boundary, boundary, boundary);
    HAS(expect);
    snprintf(expect, sizeof expect,
             "--%s\r\nContent-ID: <0.%s@mmrl.invalid>\r\nContent-type: image/jpeg\r\nContent-length: 7\r\n"
             "Content-location: https://dl.example/mhtml/0.jpg\r\nX.mmrl.Duration: 2.500000\r\n\r\n\xFF\xD8\xFFimg0\r\n"
             "--%s\r\nContent-ID: <1.%s@mmrl.invalid>\r\nContent-type: image/png\r\nContent-length: 8\r\n"
             "Content-location: https://dl.example/mhtml/1.png\r\nX.mmrl.Duration: 1.500000\r\n\r\n\x89PNGimg1\r\n"
             "--%s--\r\n\r\n",
             boundary, boundary, boundary, boundary, boundary);
    CHECK(b.size > strlen(expect) && memcmp(b.data + b.size - strlen(expect), expect, strlen(expect)) == 0);
#undef HAS
    free(b.data);
}

/* Fragments fetched at once (-N) come out the same, in order. */
static void test_concurrent_fragments(void) {
    const char *all = "[init][fragment one][fragment two][fragment three]";
    buffer expected = read_fixture("hls-expected.bin");
    mmrl_download_options o;
    progress_log log;
    mmrl_download *d = NULL;
    char state[1024];

    remove_outputs("Clip hls [hls].mp4");
    reset_server();
    memset(&log, 0, sizeof log);
    options_for(&o, &log);
    o.concurrent_fragments = 3;
    CHECK_STATUS(download("hls", &o, &d), MMRL_OK);
    CHECK(expected.data && same_file("Clip hls [hls].mp4", expected.data, expected.size));
    CHECK(srv.key_requests == 1);
    CHECK(log.finished == 1 && log.last_fragment_count == 3);
    mmrl_download_free(d);
    free(expected.data);

    remove_outputs("Clip dash [dash].mp4");
    reset_server();
    memset(&log, 0, sizeof log);
    CHECK_STATUS(download("dash", &o, &d), MMRL_OK);
    CHECK(same_file("Clip dash [dash].mp4", (const unsigned char *)all, strlen(all)));
    mmrl_download_free(d);

    /* Stopped after two fragments, the threads stop and the next call finishes the file. */
    remove_outputs("Clip dash [dash].mp4");
    reset_server();
    memset(&log, 0, sizeof log);
    log.cancel_at_fragment = 2;
    CHECK_STATUS(download("dash", &o, &d), MMRL_ERR_CANCELLED);
    out_path(state, sizeof state, "Clip dash [dash].mp4.ytdl");
    CHECK(file_exists(state));
    log.cancel_at_fragment = 0;
    CHECK_STATUS(download("dash", &o, &d), MMRL_OK);
    CHECK(same_file("Clip dash [dash].mp4", (const unsigned char *)all, strlen(all)));
    CHECK(!file_exists(state));
    mmrl_download_free(d);

    /* A missing fragment is still skipped in its place. */
    remove_outputs("Clip dash-gap [dash-gap].mp4");
    o.fragment_retries = 1;
    CHECK_STATUS(download("dash-gap", &o, &d), MMRL_OK);
    CHECK(same_file("Clip dash-gap [dash-gap].mp4", (const unsigned char *)"[init][fragment two]", 20));
    mmrl_download_free(d);
}

static unsigned long be32(const unsigned char *p) {
    return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) | ((unsigned long)p[2] << 8) | (unsigned long)p[3];
}

static void test_ism(void) {
    mmrl_selection *selection = select_case("ism");
    buffer f1 = read_fixture("ism1.bin"), f2 = read_fixture("ism2.bin");
    mmrl_download_options o;
    progress_log log;
    mmrl_download *d = NULL;
    char *name = NULL;
    buffer out;
    if (!selection || !f1.data || !f2.data) {
        CHECK(0);
        return;
    }
    memset(&log, 0, sizeof log);
    options_for(&o, &log);
    CHECK_STATUS(mmrl_prepare_filename(instance, selection, 0, &o, &name), MMRL_OK);
    if (name) {
        remove(name);
        reset_server();
        CHECK_STATUS(mmrl_download_selection(instance, selection, 0, &o, &d), MMRL_OK);
        out = read_file(name);
        CHECK(out.data && out.size > f1.size + f2.size + 16);
        if (out.data && out.size > f1.size + f2.size + 16) {
            size_t header = out.size - f1.size - f2.size;
            unsigned long ftyp = be32(out.data);
            CHECK(memcmp(out.data + 4, "ftyp", 4) == 0 && memcmp(out.data + ftyp + 4, "moov", 4) == 0);
            CHECK(ftyp + be32(out.data + ftyp) == header);
            CHECK(memcmp(out.data + header, f1.data, f1.size) == 0);
            CHECK(memcmp(out.data + header + f1.size, f2.data, f2.size) == 0);
        }
        free(out.data);
        mmrl_download_free(d);
        mmrl_free_string(name);
    }
    free(f1.data);
    free(f2.data);
    mmrl_selection_free(selection);
}

/* ---- Post-processing ---- */

typedef struct pp_log {
    int lines;
    int warnings;
    char seen[4096];     /* Every info and warning line, joined with newlines. */
    char hooks[1024];    /* "Merger:start Merger:end ..." */
    int running;
    const char *stop_at; /* Return nonzero when this postprocessor starts. */
} pp_log;

static void on_pp_log(void *user_data, mmrl_log_level level, const char *message) {
    pp_log *log = (pp_log *)user_data;
    size_t used = strlen(log->seen);
    if (level == MMRL_LOG_DEBUG) return;
    ++log->lines;
    if (level == MMRL_LOG_WARNING) ++log->warnings;
    snprintf(log->seen + used, sizeof log->seen - used, "%s\n", message);
}

static int on_pp_hook(void *user_data, const char *postprocessor, mmrl_pp_status status) {
    pp_log *log = (pp_log *)user_data;
    size_t used = strlen(log->hooks);
    if (status == MMRL_PP_RUNNING) {
        ++log->running;
        return 0;
    }
    snprintf(log->hooks + used, sizeof log->hooks - used, "%s:%s ", postprocessor,
             status == MMRL_PP_STARTED ? "start" : "end");
    return log->stop_at && status == MMRL_PP_STARTED && strcmp(log->stop_at, postprocessor) == 0;
}

static void pp_options_for(mmrl_postprocess_options *o, pp_log *log) {
    memset(log, 0, sizeof *log);
    mmrl_postprocess_options_init(o);
    o->log = on_pp_log;
    o->log_user_data = log;
    o->hook = on_pp_hook;
    o->hook_user_data = log;
}

/* --parse-metadata and --replace-in-metadata at each stage. Needs no ffmpeg. */
static void test_metadata_actions(void) {
    char url[256], video[1024];
    mmrl_result *result = NULL;
    mmrl_selection *selection = NULL;
    mmrl_select_options so;
    mmrl_download_options o;
    mmrl_postprocess_options po;
    progress_log plog;
    pp_log log;
    mmrl_download *d = NULL;
    char *name = NULL;
    const char *json;
    mmrl_metadata_action actions[4];
    mmrl_metadata_action bad[1];

    memset(actions, 0, sizeof actions);
    actions[0].parse = "title:Clip (?P<meta_word>\\w+)";
    actions[1].fields = "video:title";
    actions[1].regex = "^Clip";
    actions[1].replace = "Video";
    actions[2].parse = "post_process:%(title)s:%(final_title)s";
    actions[3].fields = "after_move:title,view_count";
    actions[3].regex = "(\\w+) (\\w+)";
    actions[3].replace = "\\2 \\1";

    out_path(video, sizeof video, "Video http [http].mp4");
    remove(video);
    snprintf(url, sizeof url, "https://dl.example/watch/%s", "http");
    CHECK_STATUS(mmrl_discover(instance, url, &result), MMRL_OK);
    if (!result) return;

    mmrl_select_options_init(&so);
    memset(bad, 0, sizeof bad);
    bad[0].parse = "nocolon";
    so.metadata_actions = bad;
    so.metadata_action_count = 1;
    CHECK_STATUS(mmrl_select_formats(instance, result, &so, &selection), MMRL_ERR_INVALID_ARGUMENT);
    CHECK(strcmp(mmrl_last_error(instance), "--parse-metadata nocolon is invalid; it should be FROM:TO, not 'nocolon'") == 0);
    bad[0].regex = "x";
    CHECK_STATUS(mmrl_select_formats(instance, result, &so, &selection), MMRL_ERR_INVALID_ARGUMENT);
    bad[0].parse = NULL;
    bad[0].fields = "title";
    CHECK_STATUS(mmrl_select_formats(instance, result, &so, &selection), MMRL_ERR_INVALID_ARGUMENT);
    so.metadata_actions = NULL;
    CHECK_STATUS(mmrl_select_formats(instance, result, &so, &selection), MMRL_ERR_INVALID_ARGUMENT);

    so.metadata_actions = actions;
    so.metadata_action_count = 4;
    CHECK_STATUS(mmrl_select_formats(instance, result, &so, &selection), MMRL_OK);
    mmrl_result_free(result);
    if (!selection) return;
    json = mmrl_selection_json(selection);
    CHECK(strstr(json, "\"meta_word\": \"http\"") != NULL || strstr(json, "\"meta_word\":\"http\"") != NULL);
    CHECK(strstr(json, "\"title\": \"Clip http\"") != NULL || strstr(json, "\"title\":\"Clip http\"") != NULL);

    memset(&plog, 0, sizeof plog);
    options_for(&o, &plog);
    CHECK_STATUS(mmrl_prepare_filename(instance, selection, 0, &o, &name), MMRL_OK);
    CHECK(name && same_path(name, video));
    mmrl_free_string(name);
    CHECK_STATUS(mmrl_download_selection(instance, selection, 0, &o, &d), MMRL_OK);
    mmrl_selection_free(selection);
    if (!d) return;
    CHECK(same_path(mmrl_download_filename(d), video));

    pp_options_for(&po, &log);
    po.fixup = MMRL_FIXUP_NEVER;
    CHECK_STATUS(mmrl_postprocess(instance, d, &po), MMRL_OK);
    CHECK(strcmp(log.hooks, "MetadataParser:start MetadataParser:end MetadataParser:start MetadataParser:end ") == 0);
    CHECK(strstr(log.seen, "[MetadataParser] Parsed final_title from '%(title)s': 'Video http'") != NULL);
    CHECK(strstr(log.seen, "[MetadataParser] Changed title to: http Video") != NULL);
    CHECK(strstr(log.seen, "Cannot replace in field view_count") == NULL);
    CHECK(strstr(log.seen, "[MetadataParser] Video does not have a view_count") != NULL);
    json = mmrl_download_info_json(d);
    CHECK(json != NULL);
    if (!json) return;
    CHECK(strstr(json, "\"final_title\": \"Video http\"") != NULL || strstr(json, "\"final_title\":\"Video http\"") != NULL);
    CHECK(strstr(json, "\"title\": \"http Video\"") != NULL || strstr(json, "\"title\":\"http Video\"") != NULL);
    CHECK(file_exists(video));
    mmrl_download_free(d);
    remove(video);
}

/* --sponsorblock-mark and --remove-chapters checks that need no ffmpeg or network. */
static void test_chapter_options(void) {
    char url[256];
    mmrl_result *result = NULL;
    mmrl_selection *selection = NULL;
    mmrl_select_options so;
    mmrl_download_options o;
    mmrl_postprocess_options po;
    progress_log plog;
    pp_log slog, log;
    mmrl_download *d = NULL;
    const char *bad_cats[] = {"sponsor,nonsense"};
    const char *mark[] = {"all,-filler"};
    const char *remove_bad[] = {"*10-x"};
    const char *titles_only[] = {"Intro", "*1:00-1:30"}; /* The range alone would make a chapter to cut. */

    snprintf(url, sizeof url, "https://dl.example/watch/%s", "http");
    CHECK_STATUS(mmrl_discover(instance, url, &result), MMRL_OK);
    if (!result) return;
    mmrl_select_options_init(&so);
    so.sponsorblock_mark = bad_cats;
    so.sponsorblock_mark_count = 1;
    CHECK_STATUS(mmrl_select_formats(instance, result, &so, &selection), MMRL_ERR_INVALID_ARGUMENT);
    CHECK(strcmp(mmrl_last_error(instance), "wrong CATS for --sponsorblock-mark: nonsense") == 0);
    so.sponsorblock_mark = NULL;
    CHECK_STATUS(mmrl_select_formats(instance, result, &so, &selection), MMRL_ERR_INVALID_ARGUMENT);
    so.sponsorblock_mark = mark;
    memset(&slog, 0, sizeof slog);
    so.log = on_pp_log;
    so.log_user_data = &slog;
    CHECK_STATUS(mmrl_select_formats(instance, result, &so, &selection), MMRL_OK);
    mmrl_result_free(result);
    if (!selection) return;
    /* Only YouTube videos are looked up, as yt-dlp does. */
    CHECK(strstr(slog.seen, "[SponsorBlock] SponsorBlock is not supported for ") != NULL);
    CHECK(strstr(mmrl_selection_json(selection), "sponsorblock_chapters") == NULL);

    memset(&plog, 0, sizeof plog);
    options_for(&o, &plog);
    remove_outputs("Clip http [http].mp4");
    CHECK_STATUS(mmrl_download_selection(instance, selection, 0, &o, &d), MMRL_OK);
    mmrl_selection_free(selection);
    if (!d) return;

    pp_options_for(&po, &log);
    po.fixup = MMRL_FIXUP_NEVER;
    po.sponsorblock_chapter_title = "%(category_names";
    CHECK_STATUS(mmrl_postprocess(instance, d, &po), MMRL_ERR_INVALID_ARGUMENT);
    CHECK(strncmp(mmrl_last_error(instance), "invalid SponsorBlock chapter title \"%(category_names\": ", 55) == 0);
    po.sponsorblock_chapter_title = NULL;
    po.remove_chapters = remove_bad;
    po.remove_chapters_count = 1;
    CHECK_STATUS(mmrl_postprocess(instance, d, &po), MMRL_ERR_INVALID_ARGUMENT);
    CHECK(strcmp(mmrl_last_error(instance), "invalid --remove-chapters time range \"*10-x\". Must be of the form \"*start-end\"") == 0);
    /* The clip has no chapters, so nothing is cut and ffmpeg is not needed. */
    po.remove_chapters = titles_only;
    po.remove_chapters_count = 1;
    CHECK_STATUS(mmrl_postprocess(instance, d, &po), MMRL_OK);
    CHECK(strcmp(log.hooks, "ModifyChapters:start ModifyChapters:end ") == 0);
    mmrl_download_free(d);
    remove_outputs("Clip http [http].mp4");
}

/* --remove-chapters and --split-chapters on a real file. */
static void test_postprocess_chapters(void) {
    mmrl_download_options o;
    mmrl_postprocess_options po;
    progress_log plog;
    pp_log log;
    mmrl_download *d = NULL;
    const char *patterns[] = {"^Intro$"};
    const char *json;
    char video[1024], uncut[1024], part[1024], answer[256];
    int i;
    const char *titles[] = {"Intro", "Main", "Outro"};

    out_path(video, sizeof video, "Clip realchapters [realchapters].mp4");
    out_path(uncut, sizeof uncut, "Clip realchapters [realchapters].uncut.mp4");
    remove(video);

    memset(&plog, 0, sizeof plog);
    options_for(&o, &plog);
    CHECK_STATUS(download_with("realchapters", 0, &o, &d), MMRL_OK);
    if (!d) return;
    pp_options_for(&po, &log);
    po.remove_chapters = patterns;
    po.remove_chapters_count = 1;
    CHECK_STATUS(mmrl_postprocess(instance, d, &po), MMRL_OK);
    CHECK(strcmp(log.hooks, "ModifyChapters:start ModifyChapters:end ") == 0);
    CHECK(strstr(log.seen, "[ModifyChapters] Removing chapters from ") != NULL);
    if (!strstr(log.seen, "[ModifyChapters] Removing chapters from ")) fprintf(stderr, "log:\n%s", log.seen);
    CHECK(file_exists(video) && !file_exists(uncut));
    probe(video, "format=duration", answer, sizeof answer);
    CHECK(atof(answer) > 2.5 && atof(answer) < 3.5);
    json = mmrl_download_info_json(d);
    CHECK(json && (strstr(json, "\"title\": \"Main\"") || strstr(json, "\"title\":\"Main\"")));
    CHECK(json && !strstr(json, "\"Intro\""));
    mmrl_download_free(d);
    remove(video);

    d = NULL;
    CHECK_STATUS(download_with("realchapters", 0, &o, &d), MMRL_OK);
    if (!d) return;
    pp_options_for(&po, &log);
    po.flags = MMRL_PP_SPLIT_CHAPTERS;
    CHECK_STATUS(mmrl_postprocess(instance, d, &po), MMRL_OK);
    CHECK(strcmp(log.hooks, "SplitChapters:start SplitChapters:end ") == 0);
    CHECK(strstr(log.seen, "[SplitChapters] Splitting video by chapters; 3 chapters found") != NULL);
    CHECK(file_exists(video));
    for (i = 0; i < 3; ++i) {
        char name[256];
        snprintf(name, sizeof name, "Clip realchapters - %03d %s [realchapters].mp4", i + 1, titles[i]);
        out_path(part, sizeof part, name);
        CHECK(file_exists(part));
        if (!file_exists(part)) fprintf(stderr, "missing %s\nlog:\n%s", part, log.seen);
        remove(part);
    }
    mmrl_download_free(d);
    remove(video);
}

/* --xattrs. The file system may not take them: then the message must say so. */
static void test_xattrs(void) {
    mmrl_download_options o;
    mmrl_postprocess_options po;
    progress_log plog;
    pp_log log;
    mmrl_download *d = NULL;
    mmrl_status st;

    memset(&plog, 0, sizeof plog);
    options_for(&o, &plog);
    remove_outputs("Clip http [http].mp4");
    CHECK_STATUS(download("http", &o, &d), MMRL_OK);
    if (!d) return;
    pp_options_for(&po, &log);
    po.fixup = MMRL_FIXUP_NEVER;
    po.flags = MMRL_PP_XATTRS;
    st = mmrl_postprocess(instance, d, &po);
    CHECK(strstr(log.seen, "[XAttrMetadata] Writing metadata to file's xattrs") != NULL);
    if (st == MMRL_OK) {
        CHECK(strcmp(log.hooks, "XAttrMetadata:start XAttrMetadata:end ") == 0);
    } else {
        CHECK(st == MMRL_ERR_POSTPROCESS && strstr(mmrl_last_error(instance), "xattrs") == NULL &&
              strstr(mmrl_last_error(instance), "extended attributes") != NULL);
    }
    mmrl_download_free(d);
    remove_outputs("Clip http [http].mp4");
}

/* --write-comments through the adapter's comments function. */
static void test_comments(void) {
    const char *cases[] = {"http", "off", "badcomment"};
    int i;
    for (i = 0; i < 3; ++i) {
        char url[256];
        mmrl_result *result = NULL;
        mmrl_selection *selection = NULL;
        mmrl_select_options so;
        pp_log slog;
        const char *json;
        snprintf(url, sizeof url, "https://dl.example/watch/%s", cases[i]);
        CHECK_STATUS(mmrl_discover(instance, url, &result), MMRL_OK);
        if (!result) continue;
        mmrl_select_options_init(&so);
        /* Without the flag the comments function is not called. */
        CHECK_STATUS(mmrl_select_formats(instance, result, &so, &selection), MMRL_OK);
        if (selection) CHECK(strstr(mmrl_selection_json(selection), "\"comments\"") == NULL);
        mmrl_selection_free(selection);
        selection = NULL;
        memset(&slog, 0, sizeof slog);
        so.flags = MMRL_SELECT_GET_COMMENTS;
        so.log = on_pp_log;
        so.log_user_data = &slog;
        if (i == 2) {
            CHECK_STATUS(mmrl_select_formats(instance, result, &so, &selection), MMRL_ERR_INVALID_RESULT);
            CHECK(strstr(mmrl_last_error(instance), "comments[1] needs text or html") != NULL);
            mmrl_result_free(result);
            continue;
        }
        CHECK_STATUS(mmrl_select_formats(instance, result, &so, &selection), MMRL_OK);
        mmrl_result_free(result);
        if (!selection) continue;
        json = mmrl_selection_json(selection);
        if (i == 0) {
            CHECK(strstr(slog.seen, "[downloads] Extracted 2 comments") != NULL);
            CHECK(strstr(json, "\"comment_count\": 2") != NULL || strstr(json, "\"comment_count\":2") != NULL);
            CHECK(strstr(json, "\"First!\"") != NULL && strstr(json, "\"is_pinned\": true") != NULL);
            CHECK(strstr(json, "to https://dl.example/watch/http") != NULL);
        } else {
            CHECK(strstr(slog.seen, "Extracted") == NULL);
            CHECK(strstr(json, "\"comments\": null") != NULL || strstr(json, "\"comments\":null") != NULL);
        }
        mmrl_selection_free(selection);
    }
}

/* --check-formats and --check-all-formats drop the format whose file is missing. */
static void test_check_formats(void) {
    mmrl_result *result = NULL;
    mmrl_result *checked = NULL;
    mmrl_selection *selection = NULL;
    mmrl_select_options so;
    CHECK_STATUS(mmrl_discover(instance, "https://dl.example/watch/checkfmt", &result), MMRL_OK);
    if (!result) return;
    mmrl_select_options_init(&so);
    so.check_formats = MMRL_CHECK_FORMATS_NONE;
    CHECK_STATUS(mmrl_select_formats(instance, result, &so, &selection), MMRL_OK);
    if (selection) CHECK(mmrl_selection_stream(selection, 0, 0)->height == 720);
    mmrl_selection_free(selection);
    selection = NULL;
    so.check_formats = MMRL_CHECK_FORMATS_SELECTED;
    CHECK_STATUS(mmrl_select_formats(instance, result, &so, &selection), MMRL_OK);
    if (selection) CHECK(mmrl_selection_stream(selection, 0, 0)->height == 360);
    mmrl_selection_free(selection);
    CHECK_STATUS(mmrl_check_all_formats(instance, result, &so, &checked), MMRL_OK);
    if (checked) {
        CHECK(mmrl_result_media_count(checked) == 1);
        CHECK(mmrl_result_media(checked, 0)->height == 360);
        mmrl_result_free(checked);
    }
    CHECK(mmrl_result_media_count(result) == 2);
    mmrl_result_free(result);
}

/* Checks that need no ffmpeg. */
static void test_postprocess_options(void) {
    mmrl_postprocess_options o;
    pp_log log;
    mmrl_download *d = NULL;
    mmrl_download_options dopts;
    progress_log plog;
    const char *bad[] = {"Merger:'unclosed"};

    memset(&plog, 0, sizeof plog);
    options_for(&dopts, &plog);
    remove_outputs("Clip merge [merge].mp4");
    CHECK_STATUS(download("merge", &dopts, &d), MMRL_OK);
    if (!d) return;

    pp_options_for(&o, &log);
    CHECK(o.struct_size == sizeof o && o.fixup == MMRL_FIXUP_DETECT_OR_WARN && o.flags == 0);
    CHECK(o.hls_use_mpegts == -1);
    CHECK_STATUS(mmrl_postprocess(NULL, d, &o), MMRL_ERR_INVALID_ARGUMENT);
    o.hls_use_mpegts = 2;
    CHECK_STATUS(mmrl_postprocess(instance, d, &o), MMRL_ERR_INVALID_ARGUMENT);
    o.hls_use_mpegts = -1;
    CHECK_STATUS(mmrl_postprocess(instance, NULL, &o), MMRL_ERR_INVALID_ARGUMENT);
    o.audio_format = "mp4";
    CHECK_STATUS(mmrl_postprocess(instance, d, &o), MMRL_ERR_INVALID_ARGUMENT);
    o.audio_format = NULL;
    o.audio_quality = "-3";
    CHECK_STATUS(mmrl_postprocess(instance, d, &o), MMRL_ERR_INVALID_ARGUMENT);
    o.audio_quality = "128K";
    o.remux_video = "exe";
    CHECK_STATUS(mmrl_postprocess(instance, d, &o), MMRL_ERR_INVALID_ARGUMENT);
    o.remux_video = "mkv";
    o.recode_video = "mp4";
    CHECK_STATUS(mmrl_postprocess(instance, d, &o), MMRL_ERR_INVALID_ARGUMENT);
    o.remux_video = o.recode_video = NULL;
    o.postprocessor_args = bad;
    o.postprocessor_args_count = 1;
    CHECK_STATUS(mmrl_postprocess(instance, d, &o), MMRL_ERR_INVALID_ARGUMENT);
    o.postprocessor_args = NULL;
    CHECK_STATUS(mmrl_postprocess(instance, d, &o), MMRL_ERR_INVALID_ARGUMENT);
    o.postprocessor_args_count = 0;
    o.struct_size = 8;
    CHECK_STATUS(mmrl_postprocess(instance, d, &o), MMRL_ERR_INVALID_ARGUMENT);

    /* Merging without ffmpeg is an error, as in yt-dlp. */
    pp_options_for(&o, &log);
    o.ffmpeg_location = MMRL_TEST_OUTPUT "/no-such-ffmpeg";
    CHECK_STATUS(mmrl_postprocess(instance, d, &o), MMRL_ERR_POSTPROCESS);
    CHECK(strstr(mmrl_last_error(instance), "merging of multiple formats but ffmpeg is not installed") != NULL);
    CHECK(strstr(log.seen, "does not exist! Continuing without ffmpeg") != NULL);
    CHECK(mmrl_download_needs_merge(d) && mmrl_download_file_count(d) == 2);
    mmrl_download_free(d);
}

static void test_postprocess_merge(void) {
    mmrl_postprocess_options o;
    pp_log log;
    mmrl_download *d = NULL;
    mmrl_download_options dopts;
    progress_log plog;
    char path[1024], answer[256], part0[1024], part1[1024];
    const char *ppa[] = {"Merger+ffmpeg_o:-metadata comment=merged-by-mmrl"};

    memset(&plog, 0, sizeof plog);
    options_for(&dopts, &plog);
    out_path(path, sizeof path, "Clip realmerge [realmerge].mp4");
    remove(path);
    CHECK_STATUS(download("realmerge", &dopts, &d), MMRL_OK);
    if (!d) return;
    CHECK(mmrl_download_needs_merge(d) && mmrl_download_file_count(d) == 2);
    snprintf(part0, sizeof part0, "%s", mmrl_download_file(d, 0));
    snprintf(part1, sizeof part1, "%s", mmrl_download_file(d, 1));

    pp_options_for(&o, &log);
    o.postprocessor_args = ppa;
    o.postprocessor_args_count = 1;
    CHECK_STATUS(mmrl_postprocess(instance, d, &o), MMRL_OK);
    CHECK(same_path(mmrl_download_filename(d), path));
    CHECK(!mmrl_download_needs_merge(d) && mmrl_download_file_count(d) == 1);
    CHECK(file_exists(path) && !file_exists(part0) && !file_exists(part1));
    CHECK(strstr(log.seen, "[Merger] Merging formats into") != NULL);
    CHECK(strstr(log.seen, "Deleting original file") != NULL);
    CHECK(strcmp(log.hooks, "Merger:start Merger:end ") == 0);
    probe(path, "stream=codec_type", answer, sizeof answer);
    CHECK(strcmp(answer, "video\naudio\n") == 0);
    probe(path, "format_tags=comment", answer, sizeof answer);
    CHECK(strcmp(answer, "merged-by-mmrl\n") == 0);
    if (strcmp(answer, "merged-by-mmrl\n") != 0) fprintf(stderr, "comment: [%s]\nlog:\n%s", answer, log.seen);

    /* A second download finds the merged file and needs nothing more. */
    mmrl_download_free(d);
    d = NULL;
    CHECK_STATUS(download("realmerge", &dopts, &d), MMRL_OK);
    CHECK(d && !mmrl_download_needs_merge(d) && mmrl_download_file_count(d) == 1);
    if (d) {
        pp_options_for(&o, &log);
        CHECK_STATUS(mmrl_postprocess(instance, d, &o), MMRL_OK);
        CHECK(log.hooks[0] == '\0');
    }
    mmrl_download_free(d);
    remove(path);
}

static void test_postprocess_audio(void) {
    mmrl_postprocess_options o;
    pp_log log;
    mmrl_download *d = NULL;
    mmrl_download_options dopts;
    progress_log plog;
    char video[1024], audio[1024], answer[256];

    memset(&plog, 0, sizeof plog);
    options_for(&dopts, &plog);
    out_path(video, sizeof video, "Clip realav [realav].mp4");
    out_path(audio, sizeof audio, "Clip realav [realav].m4a");
    remove(video);
    remove(audio);
    CHECK_STATUS(download("realav", &dopts, &d), MMRL_OK);
    if (!d) return;

    pp_options_for(&o, &log);
    o.flags = MMRL_PP_EXTRACT_AUDIO | MMRL_PP_KEEP_VIDEO | MMRL_PP_EMBED_METADATA;
    CHECK_STATUS(mmrl_postprocess(instance, d, &o), MMRL_OK);
    CHECK(same_path(mmrl_download_filename(d), audio));
    CHECK(file_exists(audio) && file_exists(video));
    CHECK(strstr(log.seen, "[ExtractAudio] Destination:") != NULL);
    CHECK(strstr(log.seen, "[Metadata] Adding metadata to") != NULL);
    CHECK(strcmp(log.hooks, "ExtractAudio:start ExtractAudio:end Metadata:start Metadata:end ") == 0);
    probe(audio, "stream=codec_type", answer, sizeof answer);
    CHECK(strcmp(answer, "audio\n") == 0);
    probe(audio, "format_tags=title", answer, sizeof answer);
    CHECK(strcmp(answer, "Clip realav\n") == 0);
    mmrl_download_free(d);
    remove(audio);

    /* Remuxing replaces the mp4 with an mkv. */
    d = NULL;
    CHECK_STATUS(download("realav", &dopts, &d), MMRL_OK);
    if (!d) return;
    pp_options_for(&o, &log);
    o.remux_video = "mkv";
    CHECK_STATUS(mmrl_postprocess(instance, d, &o), MMRL_OK);
    out_path(audio, sizeof audio, "Clip realav [realav].mkv");
    CHECK(same_path(mmrl_download_filename(d), audio));
    CHECK(file_exists(audio) && !file_exists(video));
    mmrl_download_free(d);
    remove(audio);

    /* The hook can stop post-processing. */
    d = NULL;
    CHECK_STATUS(download("realav", &dopts, &d), MMRL_OK);
    if (!d) return;
    pp_options_for(&o, &log);
    o.flags = MMRL_PP_EMBED_METADATA;
    log.stop_at = "Metadata";
    CHECK_STATUS(mmrl_postprocess(instance, d, &o), MMRL_ERR_CANCELLED);
    CHECK(file_exists(video));
    mmrl_download_free(d);
    remove(video);
}

/* ---- Files beside the video ---- */

typedef struct text_log {
    char seen[4096];
} text_log;

static void on_text_log(void *user_data, mmrl_log_level level, const char *message) {
    text_log *log = (text_log *)user_data;
    size_t used = strlen(log->seen);
    if (level == MMRL_LOG_DEBUG) return;
    snprintf(log->seen + used, sizeof log->seen - used, "%s\n", message);
}

static void test_extra_files(void) {
    mmrl_download_options o;
    mmrl_postprocess_options po;
    progress_log plog;
    pp_log pplog;
    text_log log;
    mmrl_download *d = NULL;
    char path[1024], temp[1024];
    const char *paths[] = {"infojson:meta"};
    const char *temp_paths[] = {"temp:tmpdir"};
    const char *templates[] = {"infojson:%(id)s"};
    const char *json;
    buffer b;

    /* --skip-download --write-info-json --write-description -P infojson:meta */
    memset(&plog, 0, sizeof plog);
    memset(&log, 0, sizeof log);
    options_for(&o, &plog);
    o.flags = MMRL_DOWNLOAD_SKIP_DOWNLOAD | MMRL_DOWNLOAD_WRITE_INFO_JSON | MMRL_DOWNLOAD_WRITE_DESCRIPTION;
    o.output_paths = paths;
    o.output_path_count = 1;
    o.log = on_text_log;
    o.log_user_data = &log;
    out_path(path, sizeof path, "meta/Clip http [http].info.json");
    remove(path);
    reset_server();
    CHECK_STATUS(download("http", &o, &d), MMRL_OK);
    CHECK(srv.requests == 0);
    CHECK(strstr(log.seen, "There's no video description to write") != NULL);
    CHECK(strstr(log.seen, "Writing video metadata as JSON to:") != NULL);
    b = read_file(path);
    CHECK(b.data && strstr((const char *)b.data, "\"id\": \"http\"") != NULL);
    free(b.data);
    out_path(path, sizeof path, "Clip http [http].mp4");
    CHECK(d && same_path(mmrl_download_filename(d), path));
    json = d ? mmrl_download_info_json(d) : NULL;
    CHECK(json && strstr(json, "\"_type\": \"video\"") != NULL && strstr(json, "\"_version\"") != NULL);
    CHECK(mmrl_download_info_json(NULL) == NULL);
    if (d) {
        /* yt-dlp runs no postprocessors with --skip-download. */
        pp_options_for(&po, &pplog);
        CHECK_STATUS(mmrl_postprocess(instance, d, &po), MMRL_OK);
        CHECK(pplog.hooks[0] == '\0' && pplog.lines == 0);
    }
    mmrl_download_free(d);

    /* A typed template, and a temp path the file moves out of. */
    out_path(path, sizeof path, "meta/http.info.json");
    remove(path);
    out_path(path, sizeof path, "Clip http [http].mp4");
    remove_outputs("Clip http [http].mp4");
    out_path(temp, sizeof temp, "tmpdir/Clip http [http].mp4");
    remove(temp);
    memset(&log, 0, sizeof log);
    o.flags = MMRL_DOWNLOAD_WRITE_INFO_JSON;
    o.output_templates = templates;
    o.output_template_count = 1;
    o.output_paths = temp_paths;
    reset_server();
    CHECK_STATUS(download("http", &o, &d), MMRL_OK);
    CHECK(srv.requests == 1);
    CHECK(d && same_path(mmrl_download_filename(d), temp));
    CHECK(file_exists(temp) && !file_exists(path));
    /* As in yt-dlp, the info JSON goes to its own path, not the temp one. */
    out_path(temp, sizeof temp, "http.info.json");
    CHECK(file_exists(temp));
    remove(temp);
    if (d) {
        pp_options_for(&po, &pplog);
        po.fixup = MMRL_FIXUP_NEVER;
        CHECK_STATUS(mmrl_postprocess(instance, d, &po), MMRL_OK);
        CHECK(same_file("Clip http [http].mp4", big, BIG_SIZE));
        CHECK(same_path(mmrl_download_filename(d), path));
        CHECK(strstr(pplog.seen, "[MoveFiles] Moving file") != NULL);
    }
    mmrl_download_free(d);

    /* An unknown type is not an error: the entry is the default template. */
    o.flags = MMRL_DOWNLOAD_SKIP_DOWNLOAD;
    o.output_templates = NULL;
    o.output_template_count = 0;
    o.output_paths = NULL;
    o.output_path_count = 0;
    o.struct_size = 8;
    CHECK_STATUS(download("http", &o, &d), MMRL_ERR_INVALID_ARGUMENT);
    mmrl_download_free(d);

    /* --convert-subs and --convert-thumbnails: bad values, "none", and no ffmpeg. */
    options_for(&o, &plog);
    o.flags = MMRL_DOWNLOAD_SKIP_DOWNLOAD;
    o.convert_subs = "txt";
    CHECK_STATUS(download("http", &o, &d), MMRL_ERR_INVALID_ARGUMENT);
    CHECK(strstr(mmrl_last_error(instance), "invalid subtitle format \"txt\" given") != NULL);
    o.convert_subs = NULL;
    o.convert_thumbnails = "gif";
    CHECK_STATUS(download("http", &o, &d), MMRL_ERR_INVALID_ARGUMENT);
    o.convert_thumbnails = "none";
    o.convert_subs = "none";
    CHECK_STATUS(download("http", &o, &d), MMRL_OK);
    mmrl_download_free(d);
    o.convert_thumbnails = NULL;
    o.convert_subs = "vtt";
    o.ffmpeg_location = MMRL_TEST_OUTPUT "/no-such-ffmpeg";
    out_path(path, sizeof path, "Clip realembed [realembed].en.srt");
    remove(path);
    CHECK_STATUS(download_with("realembed", MMRL_SELECT_WRITE_SUBS, &o, &d), MMRL_ERR_POSTPROCESS);
    CHECK(strncmp(mmrl_last_error(instance), "Preprocessing: ", 15) == 0);
    CHECK(d == NULL && file_exists(path));
    remove(path);
}

/* --embed-subs, --embed-thumbnail and --embed-info-json, with --convert-subs and --convert-thumbnails first. */
static void test_postprocess_embed(void) {
    mmrl_download_options o;
    mmrl_postprocess_options po;
    progress_log plog;
    pp_log log;
    mmrl_download *d = NULL;
    char video[1024], srt[1024], vtt[1024], png[1024], jpg[1024], mkv[1024], temp[1024], answer[256];

    out_path(video, sizeof video, "Clip realembed [realembed].mp4");
    out_path(srt, sizeof srt, "Clip realembed [realembed].en.srt");
    out_path(vtt, sizeof vtt, "Clip realembed [realembed].en.vtt");
    out_path(png, sizeof png, "Clip realembed [realembed].png");
    out_path(jpg, sizeof jpg, "Clip realembed [realembed].jpg");
    out_path(mkv, sizeof mkv, "Clip realembed [realembed].mkv");
    out_path(temp, sizeof temp, "Clip realembed [realembed].info.json.temp");
    remove(video);
    remove(mkv);

    memset(&plog, 0, sizeof plog);
    options_for(&o, &plog);
    o.flags = MMRL_DOWNLOAD_WRITE_THUMBNAIL;
    o.convert_subs = "vtt";
    o.convert_thumbnails = "jpg";
    CHECK_STATUS(download_with("realembed", MMRL_SELECT_WRITE_SUBS, &o, &d), MMRL_OK);
    if (!d) return;
    CHECK(file_exists(vtt) && !file_exists(srt) && file_exists(jpg) && !file_exists(png));

    pp_options_for(&po, &log);
    po.flags = MMRL_PP_EMBED_SUBS | MMRL_PP_EMBED_THUMBNAIL | MMRL_PP_EMBED_METADATA;
    CHECK_STATUS(mmrl_postprocess(instance, d, &po), MMRL_OK);
    CHECK(strcmp(log.hooks, "EmbedSubtitle:start EmbedSubtitle:end Metadata:start Metadata:end "
                            "EmbedThumbnail:start EmbedThumbnail:end ") == 0);
    if (strcmp(log.hooks, "EmbedSubtitle:start EmbedSubtitle:end Metadata:start Metadata:end "
                          "EmbedThumbnail:start EmbedThumbnail:end ") != 0) {
        fprintf(stderr, "hooks: %s\nlog:\n%s", log.hooks, log.seen);
    }
    CHECK(same_path(mmrl_download_filename(d), video));
    CHECK(file_exists(video) && !file_exists(vtt) && !file_exists(jpg));
    CHECK(strstr(log.seen, "[EmbedSubtitle] Embedding subtitles in") != NULL);
    CHECK(strstr(log.seen, "[EmbedThumbnail] ffmpeg: Adding thumbnail to") != NULL);
    probe(video, "stream=codec_type", answer, sizeof answer);
    CHECK(strcmp(answer, "video\naudio\nsubtitle\nvideo\n") == 0);
    if (strcmp(answer, "video\naudio\nsubtitle\nvideo\n") != 0) fprintf(stderr, "streams: [%s]\nlog:\n%s", answer, log.seen);
    probe(video, "stream_disposition=attached_pic", answer, sizeof answer);
    CHECK(strcmp(answer, "0\n0\n0\n1\n") == 0);
    mmrl_download_free(d);
    remove(video);

    /* Into mkv, keeping the files, with the info JSON written just to attach it. */
    d = NULL;
    o.convert_subs = NULL;
    o.convert_thumbnails = NULL;
    CHECK_STATUS(download_with("realembed", MMRL_SELECT_WRITE_SUBS, &o, &d), MMRL_OK);
    if (!d) return;
    pp_options_for(&po, &log);
    po.remux_video = "mkv";
    po.flags = MMRL_PP_EMBED_SUBS | MMRL_PP_KEEP_SUBS | MMRL_PP_EMBED_THUMBNAIL | MMRL_PP_KEEP_THUMBNAIL |
               MMRL_PP_EMBED_INFO_JSON;
    CHECK_STATUS(mmrl_postprocess(instance, d, &po), MMRL_OK);
    CHECK(same_path(mmrl_download_filename(d), mkv));
    CHECK(file_exists(mkv) && file_exists(srt) && file_exists(png) && !file_exists(temp));
    probe(mkv, "stream_tags=mimetype", answer, sizeof answer);
    CHECK(strstr(answer, "application/json") != NULL && strstr(answer, "image/png") != NULL);
    if (!strstr(answer, "application/json") || !strstr(answer, "image/png")) fprintf(stderr, "tags: [%s]\nlog:\n%s", answer, log.seen);
    probe(mkv, "stream=codec_type", answer, sizeof answer);
    CHECK(strstr(answer, "subtitle") != NULL);
    mmrl_download_free(d);

    /* Both info JSON flags at once is a mistake. */
    d = NULL;
    CHECK_STATUS(download_with("realembed", 0, &o, &d), MMRL_OK);
    if (d) {
        pp_options_for(&po, &log);
        po.flags = MMRL_PP_EMBED_INFO_JSON | MMRL_PP_NO_EMBED_INFO_JSON;
        CHECK_STATUS(mmrl_postprocess(instance, d, &po), MMRL_ERR_INVALID_ARGUMENT);
    }
    mmrl_download_free(d);
    remove(mkv);
    remove(srt);
    remove(png);
}


/* ---- Sections (FFmpegFD) ---- */

/* A file's bytes with a NUL after them, for strstr. */
static buffer read_text(const char *path) {
    buffer b = read_file(path);
    unsigned char *t;
    if (!b.data) return b;
    t = (unsigned char *)realloc(b.data, b.size + 1);
    if (!t) {
        free(b.data);
        b.data = NULL;
        return b;
    }
    t[b.size] = 0;
    b.data = t;
    return b;
}

#ifndef _WIN32
/* A stand-in for ffmpeg that writes its arguments to args.txt beside it and "cut" to its last argument. */
static void write_fake_ffmpeg(const char *dir, int exit_code, int delay) {
    char path[1024], script[1024];
    FILE *f;
    snprintf(path, sizeof path, "mkdir -p \"%s\"", dir);
    CHECK(system(path) == 0);
    snprintf(path, sizeof path, "%s/ffmpeg", dir);
    snprintf(script, sizeof script,
             "#!/bin/sh\n"
             "case \"$1\" in -version|-bsfs) echo 'ffmpeg version 6.1.1 Copyright'; exit 0;; esac\n"
             "printf '%%s\\n' \"$@\" > \"$(dirname \"$0\")/args.txt\"\n"
             "for last; do :; done\n"
             "printf cut > \"${last#file:}\"\n"
             "%s%d\n",
             delay ? "exec sleep " : "exit ", delay ? delay : exit_code); /* exec: no child left holding ffmpeg's pipes. */
    f = fopen(path, "wb");
    CHECK(f != NULL);
    if (!f) return;
    fputs(script, f);
    fclose(f);
    CHECK(chmod(path, 0755) == 0);
}
#endif

#ifndef _WIN32
/* A stand-in for curl, wget, aria2c or axel: answers its version check, writes its arguments to args.txt beside
   it, its input to stdin.txt and the cookie file it is given to cookies.copy, writes "ext" to the file it is
   told to write, and exits with exit_code. */
static void write_fake_tool(const char *dir, const char *name, const char *version, int exit_code) {
    char path[1100], script[2048];
    FILE *f;
    snprintf(path, sizeof path, "mkdir -p \"%s\"", dir);
    CHECK(system(path) == 0);
    snprintf(path, sizeof path, "%s/%s", dir, name);
    snprintf(script, sizeof script,
             "#!/bin/sh\n"
             "case \"$1\" in -V|-v|--version) echo '%s'; exit 0;; esac\n"
             "printf '%%s\\n' \"$@\" > \"$(dirname \"$0\")/args.txt\"\n"
             "cat > \"$(dirname \"$0\")/stdin.txt\"\n"
             "rm -f \"$(dirname \"$0\")/cookies.copy\"\n"
             "prev= out= dir=\n"
             "for a; do\n"
             "  case \"$prev\" in -o|-O|--output|--out) out=$a;; --dir) dir=$a;; --load-cookies) cp \"$a\" \"$(dirname \"$0\")/cookies.copy\";; esac\n"
             "  case \"$a\" in --load-cookies=*) cp \"${a#--load-cookies=}\" \"$(dirname \"$0\")/cookies.copy\";; esac\n"
             "  prev=$a\n"
             "done\n"
             "printf ext > \"$dir$out\"\n"
             "exit %d\n",
             version, exit_code);
    f = fopen(path, "wb");
    CHECK(f != NULL);
    if (!f) return;
    fputs(script, f);
    fclose(f);
    CHECK(chmod(path, 0755) == 0);
}
#endif

static void test_sections(void) {
    mmrl_download_options o;
    progress_log log;
    mmrl_download *d = NULL;
    memset(&log, 0, sizeof log);
    options_for(&o, &log);

    /* No ffmpeg: a section can't be downloaded at all. */
    o.ffmpeg_location = MMRL_TEST_OUTPUT "/no-such-ffmpeg";
    CHECK_STATUS(download("section-dash", &o, &d), MMRL_ERR_UNSUPPORTED);
    CHECK(strstr(mmrl_last_error(instance), "but ffmpeg is not installed. Aborting") != NULL);
    mmrl_download_free(d);

#ifndef _WIN32
    {
        char ok[1024], fail[1024], args[1100];
        buffer got;
        snprintf(ok, sizeof ok, "%s/fake-ffmpeg-ok", MMRL_TEST_OUTPUT);
        snprintf(fail, sizeof fail, "%s/fake-ffmpeg-fail", MMRL_TEST_OUTPUT);
        write_fake_ffmpeg(ok, 0, 0);
        write_fake_ffmpeg(fail, 3, 0);

        /* Smooth Streaming is not something ffmpeg is given, so it can't be cut. */
        o.ffmpeg_location = ok;
        CHECK_STATUS(download("section-ism", &o, &d), MMRL_ERR_UNSUPPORTED);
        CHECK(strcmp(mmrl_last_error(instance), "This format cannot be partially downloaded. Aborting") == 0);
        mmrl_download_free(d);

        /* ffmpeg reads a DASH manifest itself, and takes its first stream. */
        remove_outputs("Clip section-dash [section-dash].mp4");
        CHECK_STATUS(download("section-dash", &o, &d), MMRL_OK);
        mmrl_download_free(d);
        snprintf(args, sizeof args, "%s/args.txt", ok);
        got = read_text(args);
        CHECK(got.data && strstr((const char *)got.data, "\n-ss\n1\n-i\nhttps://dl.example/dash/manifest.mpd\n-c\ncopy\n-map\n0:0\n") != NULL);
        free(got.data);
        remove_outputs("Clip section-dash [section-dash].mp4");

        remove_outputs("Clip section [section].mp4");
        reset_server();
        memset(&log, 0, sizeof log);
        CHECK_STATUS(download("section", &o, &d), MMRL_OK);
        CHECK(srv.requests == 0); /* ffmpeg fetches the media itself. */
        CHECK(same_file("Clip section [section].mp4", (const unsigned char *)"cut", 3));
        CHECK(log.finished == 1);
        mmrl_download_free(d);
        snprintf(args, sizeof args, "%s/args.txt", ok);
        got = read_text(args);
        CHECK(got.data && strstr((const char *)got.data,
                                 "-y\n-hide_banner\n-headers\nUser-Agent: mmrl/") == (const char *)got.data);
        CHECK(got.data && strstr((const char *)got.data, "\r\n\n-ss\n2\n-t\n2.5\n-i\nhttps://dl.example/files/http.bin\n"
                                                         "-c\ncopy\n-f\nmp4\nfile:") != NULL);
        CHECK(got.data && strstr((const char *)got.data, "Clip section [section].mp4.part\n") != NULL);
        free(got.data);

        /* The file is there: nothing runs again. */
        memset(&log, 0, sizeof log);
        remove(args);
        CHECK_STATUS(download("section", &o, &d), MMRL_OK);
        CHECK(log.already == 1 && !file_exists(args));
        mmrl_download_free(d);

        remove_outputs("Clip section [section].mp4");
        o.ffmpeg_location = fail;
        o.force_keyframes_at_cuts = 1;
        o.ffmpeg_log_level = 1;
        CHECK_STATUS(download("section", &o, &d), MMRL_ERR_DOWNLOAD);
        CHECK(strcmp(mmrl_last_error(instance), "ffmpeg exited with code 3") == 0);
        mmrl_download_free(d);
        snprintf(args, sizeof args, "%s/args.txt", fail);
        got = read_text(args);
        CHECK(got.data && strstr((const char *)got.data, "-y\n-loglevel\nquiet\n-hide_banner\n") == (const char *)got.data);
        CHECK(got.data && strstr((const char *)got.data, "\n-c\ncopy\n") == NULL); /* Re-encoded at the cuts. */
        free(got.data);
        remove_outputs("Clip section [section].mp4");
    }
#endif
}

static void test_downloaders(void) {
    mmrl_download_options o;
    progress_log log;
    mmrl_download *d = NULL;
    mmrl_downloader_choice choice[2];
    memset(&log, 0, sizeof log);
    options_for(&o, &log);

    /* A downloader yt-dlp has no name for is an error before anything runs. */
    choice[0].protocol = "default";
    choice[0].downloader = "nope";
    o.downloaders = choice;
    o.downloader_count = 1;
    CHECK_STATUS(download("http", &o, &d), MMRL_ERR_INVALID_ARGUMENT);
    CHECK(strcmp(mmrl_last_error(instance), "No such external downloader \"nope\"") == 0);
    choice[0].protocol = "ftps";
    choice[0].downloader = "native";
    CHECK_STATUS(download("http", &o, &d), MMRL_ERR_INVALID_ARGUMENT);

    /* A downloader that is not installed is passed over. */
    choice[0].protocol = "default";
    choice[0].downloader = MMRL_TEST_OUTPUT "/no-such-dir/aria2c";
    remove_outputs("Clip http [http].mp4");
    reset_server();
    CHECK_STATUS(download("http", &o, &d), MMRL_OK);
    CHECK(srv.requests > 0);
    mmrl_download_free(d);
    remove_outputs("Clip http [http].mp4");

    /* Live HLS goes to ffmpeg; without it, MMRL's own downloader follows the stream. */
    o.downloaders = NULL;
    o.downloader_count = 0;
    o.ffmpeg_location = MMRL_TEST_OUTPUT "/no-such-ffmpeg";
    remove_outputs("Clip live-hls [live-hls].mp4");
    reset_server();
    CHECK_STATUS(download("live-hls", &o, &d), MMRL_OK);
    CHECK(srv.requests > 0);
    mmrl_download_free(d);
    remove_outputs("Clip live-hls [live-hls].mp4");

#ifndef _WIN32
    {
        char ok[1024], slow[1024], args[1100];
        mmrl_downloader_args extra[2];
        const char *in_args[] = {"-in-one"}, *out_args[] = {"-out", "x"};
        buffer got;
        snprintf(ok, sizeof ok, "%s/fake-ffmpeg-ok", MMRL_TEST_OUTPUT);
        snprintf(slow, sizeof slow, "%s/fake-ffmpeg-slow", MMRL_TEST_OUTPUT);
        snprintf(args, sizeof args, "%s/args.txt", ok);
        write_fake_ffmpeg(ok, 0, 0);
        write_fake_ffmpeg(slow, 0, 5);
        o.ffmpeg_location = ok;

        remove_outputs("Clip live-hls [live-hls].mp4");
        reset_server();
        CHECK_STATUS(download("live-hls", &o, &d), MMRL_OK);
        CHECK(srv.requests == 0);
        mmrl_download_free(d);
        got = read_text(args);
        CHECK(got.data && strstr((const char *)got.data, "\n-i\nhttps://dl.example/hls/media.m3u8\n") != NULL);
        free(got.data);
        remove_outputs("Clip live-hls [live-hls].mp4");

        /* --hls-prefer-ffmpeg, with arguments for ffmpeg's first input and its output. */
        extra[0].name = "ffmpeg_i1";
        extra[0].args = in_args;
        extra[0].arg_count = 1;
        extra[1].name = "FFmpeg_o";
        extra[1].args = out_args;
        extra[1].arg_count = 2;
        o.downloader_args = extra;
        o.downloader_args_count = 2;
        o.hls_prefer_native = 0;
        remove_outputs("Clip hls [hls].mp4");
        reset_server();
        memset(&log, 0, sizeof log);
        CHECK_STATUS(download("hls", &o, &d), MMRL_OK);
        CHECK(srv.requests == 0 && log.finished == 1);
        mmrl_download_free(d);
        got = read_text(args);
        CHECK(got.data && strstr((const char *)got.data, "\n-in-one\n-i\nhttps://dl.example/hls/media.m3u8\n") != NULL);
        CHECK(got.data && strstr((const char *)got.data, "\n-out\nx\nfile:") != NULL);
        free(got.data);
        remove_outputs("Clip hls [hls].mp4");
        o.downloader_args = NULL;
        o.downloader_args_count = 0;

        /* --downloader m3u8:native wins over --hls-prefer-ffmpeg. */
        choice[0].protocol = "M3U8";
        choice[0].downloader = "Native";
        o.downloaders = choice;
        o.downloader_count = 1;
        reset_server();
        CHECK_STATUS(download("hls", &o, &d), MMRL_OK);
        CHECK(srv.requests > 0);
        mmrl_download_free(d);
        remove_outputs("Clip hls [hls].mp4");
        o.hls_prefer_native = -1;

        /* --downloader ffmpeg: one ffmpeg run reads both streams, so nothing is left to merge. */
        choice[0].protocol = "default";
        choice[0].downloader = "/usr/local/bin/ffmpeg.exe";
        reset_server();
        CHECK_STATUS(download("merge", &o, &d), MMRL_OK);
        CHECK(srv.requests == 0);
        CHECK(d && !mmrl_download_needs_merge(d) && mmrl_download_file_count(d) == 1);
        if (d) remove_outputs(strrchr(mmrl_download_filename(d), '/') + 1);
        mmrl_download_free(d);
        got = read_text(args);
        CHECK(got.data && strstr((const char *)got.data, "\n-i\nhttps://dl.example/files/video.bin\n") != NULL);
        CHECK(got.data && strstr((const char *)got.data, "\n-i\nhttps://dl.example/files/audio.bin\n-c\ncopy\n-map\n0:0\n-map\n1:0\n") != NULL);
        free(got.data);

        /* The host hears of the part file while ffmpeg runs, and can stop it. */
        o.ffmpeg_location = slow;
        memset(&log, 0, sizeof log);
        log.cancel_at = 2;
        remove_outputs("Clip http [http].mp4");
        CHECK_STATUS(download("http", &o, &d), MMRL_ERR_CANCELLED);
        CHECK(log.calls == 2);
        mmrl_download_free(d);
        remove_outputs("Clip http [http].mp4");
    }
#endif
}

static void test_external_downloaders(void) {
#ifndef _WIN32
    mmrl_download_options o;
    progress_log log;
    mmrl_download *d = NULL;
    mmrl_downloader_choice choice;
    char dir[1024], tool[1100], args[1100], cookies[1100];
    buffer got;
    const char *file = "Clip http [http].mp4";
    memset(&log, 0, sizeof log);
    options_for(&o, &log);
    snprintf(dir, sizeof dir, "%s/fake-tools", MMRL_TEST_OUTPUT);
    snprintf(args, sizeof args, "%s/args.txt", dir);
    choice.protocol = "default";
    choice.downloader = tool;
    o.downloaders = &choice;
    o.downloader_count = 1;

    /* A program that isn't there is passed over. */
    snprintf(tool, sizeof tool, "%s/no-such/curl", MMRL_TEST_OUTPUT);
    remove_outputs(file);
    reset_server();
    CHECK_STATUS(download("http", &o, &d), MMRL_OK);
    CHECK(srv.requests > 0);
    mmrl_download_free(d);

    /* curl gets yt-dlp's arguments, and the host hears of its progress as of ffmpeg's. */
    write_fake_tool(dir, "curl", "curl 8.5.0 (x86_64-pc-linux-gnu)", 0);
    snprintf(tool, sizeof tool, "%s/curl", dir);
    o.no_progress = 1;
    o.rate_limit = 51200;
    remove_outputs(file);
    reset_server();
    memset(&log, 0, sizeof log);
    CHECK_STATUS(download("http", &o, &d), MMRL_OK);
    CHECK(srv.requests == 0 && log.finished == 1);
    CHECK(same_file(file, (const unsigned char *)"ext", 3));
    mmrl_download_free(d);
    got = read_text(args);
    CHECK(got.data && strstr((const char *)got.data, "--location\n-o\n") == (const char *)got.data);
    CHECK(got.data && strstr((const char *)got.data, "Clip http [http].mp4.part\n--compressed\n--cookie\n-\n--header\nUser-Agent: mmrl/") != NULL);
    CHECK(got.data && strstr((const char *)got.data, "\n--continue-at\n-\n--silent\n--limit-rate\n51200\n--retry\n10\n--\n"
                                                     "https://dl.example/files/http.bin\n") != NULL);
    free(got.data);
    o.no_progress = -1;
    o.rate_limit = 0;

    /* An older curl reads cookies from /dev/fd/0 where that is a link (as on Linux), and from a file elsewhere. */
    write_fake_tool(dir, "curl", "curl 7.50.0 (x86_64-pc-linux-gnu)", 0);
    remove_outputs(file);
    CHECK_STATUS(download("http", &o, &d), MMRL_OK);
    mmrl_download_free(d);
    got = read_text(args);
    {
        struct stat fd0;
        if (lstat("/dev/fd/0", &fd0) == 0 && S_ISLNK(fd0.st_mode)) {
            CHECK(got.data && strstr((const char *)got.data, "\n--cookie\n/dev/fd/0\n") != NULL);
        } else {
            CHECK(got.data && strstr((const char *)got.data, ".cookies\n--header\n") != NULL);
        }
    }
    free(got.data);

    /* wget is given a cookies file, which is gone afterwards. */
    write_fake_tool(dir, "wget", "GNU Wget 1.21.4", 0);
    snprintf(tool, sizeof tool, "%s/wget", dir);
    o.flags |= MMRL_DOWNLOAD_NO_PART;
    remove_outputs(file);
    CHECK_STATUS(download("http", &o, &d), MMRL_OK);
    CHECK(same_file(file, (const unsigned char *)"ext", 3));
    mmrl_download_free(d);
    got = read_text(args);
    CHECK(got.data && strstr((const char *)got.data, "-nv\n--compression=auto\n--load-cookies\n") != NULL);
    cookies[0] = '\0';
    if (got.data) {
        const char *at = strstr((const char *)got.data, "--load-cookies\n");
        if (at) sscanf(at + strlen("--load-cookies\n"), "%1023[^\n]", cookies);
    }
    CHECK(strstr(cookies, ".cookies") != NULL && !file_exists(cookies));
    CHECK(got.data && strstr((const char *)got.data, "\n--tries\n10\n--\nhttps://dl.example/files/http.bin\n") != NULL);
    free(got.data);
    o.flags &= ~MMRL_DOWNLOAD_NO_PART;

    /* aria2c is told the folder and the name apart, with its arguments from --downloader-args. */
    {
        mmrl_downloader_args extra;
        const char *list[] = {"--quiet"};
        char expect[1400];
        extra.name = "aria2c";
        extra.args = list;
        extra.arg_count = 1;
        o.downloader_args = &extra;
        o.downloader_args_count = 1;
        o.update_time = 1;
        write_fake_tool(dir, "aria2c", "aria2 version 1.37.0", 0);
        snprintf(tool, sizeof tool, "%s/aria2c", dir);
        remove_outputs(file);
        CHECK_STATUS(download("http", &o, &d), MMRL_OK);
        CHECK(same_file(file, (const unsigned char *)"ext", 3));
        mmrl_download_free(d);
        got = read_text(args);
        snprintf(expect, sizeof expect,
                 "--check-certificate=true\n--remote-time=true\n--remove-control-file=false\n--quiet\n"
                 "--allow-overwrite=true\n--always-resume=false\n--auto-file-renaming=false\n--force-save=false\n"
                 "--dir\n%s/\n--out\n./Clip http [http].mp4.part\n--\nhttps://dl.example/files/http.bin\n",
                 MMRL_TEST_OUTPUT);
        CHECK(got.data && strstr((const char *)got.data, expect) != NULL);
        free(got.data);
        o.downloader_args = NULL;
        o.downloader_args_count = 0;
        o.update_time = -1;
    }

    /* --source-address and --no-check-certificate reach curl, wget and aria2c as yt-dlp passes them. */
    {
        mmrl_instance *plain = instance;
        mmrl_config config;
        char adapters[1024];
        static const char *const names[] = {"curl", "wget", "aria2c"};
        static const char *const expected[] = {
            "\n--interface\n10.0.0.5\n--insecure\n--\n",
            "\n--bind-address\n10.0.0.5\n--no-check-certificate\n--\n",
            "\n--interface\n10.0.0.5\n--check-certificate=false\n",
        };
        size_t k;
        mmrl_config_init(&config);
        snprintf(adapters, sizeof adapters, "%s/adapters/downloads", MMRL_TEST_FIXTURES);
        config.adapter_dir = adapters;
        config.disable_builtin_transport = 1;
        config.disable_generic = 1;
        config.fetch = fake_fetch;
        config.source_address = "10.0.0.5";
        config.no_check_certificate = 1;
        CHECK_STATUS(mmrl_create(&config, &instance), MMRL_OK);
        for (k = 0; instance && k < sizeof names / sizeof names[0]; ++k) {
            snprintf(tool, sizeof tool, "%s/%s", dir, names[k]);
            remove_outputs(file);
            CHECK_STATUS(download("http", &o, &d), MMRL_OK);
            mmrl_download_free(d);
            got = read_text(args);
            CHECK(got.data && strstr((const char *)got.data, expected[k]) != NULL);
            free(got.data);
        }
        mmrl_destroy(instance);
        instance = plain;
    }

    /* A failing program is an error with yt-dlp's message. */
    write_fake_tool(dir, "axel", "Axel 2.17.11", 4);
    snprintf(tool, sizeof tool, "%s/axel", dir);
    remove_outputs(file);
    CHECK_STATUS(download("http", &o, &d), MMRL_ERR_DOWNLOAD);
    CHECK(strcmp(mmrl_last_error(instance), "axel exited with code 4") == 0);
    mmrl_download_free(d);
    got = read_text(args);
    CHECK(got.data && strstr((const char *)got.data, "-o\n") == (const char *)got.data);
    free(got.data);

    /* Each stream of a merged format is its own run, and is left for merging. */
    snprintf(tool, sizeof tool, "%s/curl", dir);
    reset_server();
    CHECK_STATUS(download("merge", &o, &d), MMRL_OK);
    CHECK(srv.requests == 0);
    CHECK(d && mmrl_download_needs_merge(d) && mmrl_download_file_count(d) == 2);
    if (d) {
        size_t i;
        for (i = 0; i < mmrl_download_file_count(d); ++i) remove_outputs(strrchr(mmrl_download_file(d, i), '/') + 1);
    }
    mmrl_download_free(d);
    remove_outputs(file);

    /* The instance's cookies go along, as yt-dlp passes its cookiejar. These are session cookies, which
       count as expired once a cookie file has been written, so later tests do not send them. */
    {
        char jar[1100], stdin_txt[1100], copy[1100];
        FILE *f;
        snprintf(jar, sizeof jar, "%s/jar.txt", dir);
        snprintf(stdin_txt, sizeof stdin_txt, "%s/stdin.txt", dir);
        snprintf(copy, sizeof copy, "%s/cookies.copy", dir);
        f = fopen(jar, "wb");
        CHECK(f != NULL);
        if (f) {
            fputs("# Netscape HTTP Cookie File\n"
                  "dl.example\tFALSE\t/\tFALSE\t0\tsid\ta b\n"
                  "other.example\tFALSE\t/\tFALSE\t0\tnot\tsent\n", f);
            fclose(f);
        }
        CHECK_STATUS(mmrl_load_cookies(instance, jar, NULL, NULL), MMRL_OK);

        /* curl reads the cookie lines on its input, with no header and an empty expiry for a session cookie. */
        write_fake_tool(dir, "curl", "curl 8.5.0 (x86_64-pc-linux-gnu)", 0);
        snprintf(tool, sizeof tool, "%s/curl", dir);
        remove_outputs(file);
        CHECK_STATUS(download("http", &o, &d), MMRL_OK);
        mmrl_download_free(d);
        got = read_text(stdin_txt);
        CHECK(got.data && strcmp((const char *)got.data, "dl.example\tFALSE\t/\tFALSE\t\tsid\ta b\n"
                                                         "other.example\tFALSE\t/\tFALSE\t\tnot\tsent\n") == 0);
        free(got.data);

        /* axel gets the Cookie header of the URL, and no redirects. */
        write_fake_tool(dir, "axel", "Axel 2.17.11", 0);
        snprintf(tool, sizeof tool, "%s/axel", dir);
        remove_outputs(file);
        CHECK_STATUS(download("http", &o, &d), MMRL_OK);
        mmrl_download_free(d);
        got = read_text(args);
        CHECK(got.data && strstr((const char *)got.data, "\n-H\nCookie: sid=a b\n--max-redirect=0\n--\n") != NULL);
        free(got.data);

        /* wget gets the whole jar in a file, as YoutubeDLCookieJar.save writes it. */
        snprintf(tool, sizeof tool, "%s/wget", dir);
        remove_outputs(file);
        CHECK_STATUS(download("http", &o, &d), MMRL_OK);
        mmrl_download_free(d);
        got = read_text(copy);
        CHECK(got.data && strcmp((const char *)got.data, "# Netscape HTTP Cookie File\n# This file is generated by MMRL.  Do not edit.\n\n"
                                                         "dl.example\tFALSE\t/\tFALSE\t0\tsid\ta b\n"
                                                         "other.example\tFALSE\t/\tFALSE\t0\tnot\tsent\n") == 0);
        free(got.data);

        /* Saving gave the session cookies an expiry of 0, as yt-dlp's save does: curl still reads them,
           but axel is sent none. */
        snprintf(tool, sizeof tool, "%s/curl", dir);
        remove_outputs(file);
        CHECK_STATUS(download("http", &o, &d), MMRL_OK);
        mmrl_download_free(d);
        got = read_text(stdin_txt);
        CHECK(got.data && strstr((const char *)got.data, "dl.example\tFALSE\t/\tFALSE\t0\tsid\ta b\n") != NULL);
        free(got.data);
        snprintf(tool, sizeof tool, "%s/axel", dir);
        remove_outputs(file);
        CHECK_STATUS(download("http", &o, &d), MMRL_OK);
        mmrl_download_free(d);
        got = read_text(args);
        CHECK(got.data && strstr((const char *)got.data, "Cookie:") == NULL);
        free(got.data);
        remove_outputs(file);
        remove(jar);
    }
#endif
}

/* file: URLs (with enable_file_urls) and data: URLs are read without the fetch callback, as urllib reads them. */
static void test_local_urls(void) {
    char dir[1024], source[1024], url[1300];
    const char *file = "local-source [local-source].mp4";
    const char *data_file = "mp4;base64,AAAA [mp4;base64,AAAA].mp4";
    static const unsigned char zeros[3] = {0, 0, 0};
    mmrl_config config;
    mmrl_instance *local = NULL;
    mmrl_result *result = NULL;
    mmrl_selection *selection = NULL;
    mmrl_download_options o;
    progress_log log;
    mmrl_download *d = NULL;
    int pass;

    out_path(source, sizeof source, "local-source.mp4");
    write_bytes(source, big, BIG_SIZE);
    snprintf(url, sizeof url, "file://%s%s", source[0] == '/' ? "" : "/", source);
#ifdef _WIN32
    {
        char *c;
        for (c = url; *c; ++c) {
            if (*c == '\\') *c = '/';
        }
    }
#endif
    mmrl_config_init(&config);
    snprintf(dir, sizeof dir, "%s/adapters/downloads", MMRL_TEST_FIXTURES);
    config.adapter_dir = dir;
    config.disable_builtin_transport = 1;
    config.fetch = fake_fetch;
    config.enable_file_urls = 1;
    CHECK_STATUS(mmrl_create(&config, &local), MMRL_OK);
    if (!local) return;
    for (pass = 0; pass < 2; ++pass) {
        const char *target = pass == 0 ? url : "data:video/mp4;base64,AAAA";
        const char *name = pass == 0 ? file : data_file;
        remove_outputs(name);
        reset_server();
        memset(&log, 0, sizeof log);
        options_for(&o, &log);
        result = NULL;
        selection = NULL;
        CHECK_STATUS(mmrl_discover(local, target, &result), MMRL_OK);
        if (!result) {
            fprintf(stderr, "  %s: %s\n", target, mmrl_last_error(local));
            continue;
        }
        CHECK_STATUS(mmrl_select_formats(local, result, NULL, &selection), MMRL_OK);
        mmrl_result_free(result);
        if (!selection) continue;
        CHECK_STATUS(mmrl_download_selection(local, selection, 0, &o, &d), MMRL_OK);
        mmrl_selection_free(selection);
        CHECK(pass == 0 ? same_file(name, big, BIG_SIZE) : same_file(name, zeros, sizeof zeros));
        CHECK(log.finished == 1 && srv.requests == 0);
        mmrl_download_free(d);
        d = NULL;
        remove_outputs(name);
    }
    mmrl_destroy(local);
    remove(source);
}

int main(void) {
    char dir[1024];
    mmrl_config config;
    unsigned i;
    init_fetch_lock();
    for (i = 0; i < BIG_SIZE; ++i) big[i] = (unsigned char)((i * 7u + 3u) ^ (i >> 8));

    mmrl_config_init(&config);
    snprintf(dir, sizeof dir, "%s/adapters/downloads", MMRL_TEST_FIXTURES);
    config.adapter_dir = dir;
    config.disable_builtin_transport = 1;
    config.disable_generic = 1;
    config.fetch = fake_fetch;
    if (mmrl_create(&config, &instance) != MMRL_OK) {
        fprintf(stderr, "mmrl_create failed: %s\n", mmrl_last_create_error());
        return 1;
    }
    test_filename();
    test_http();
    test_resume_and_cancel();
    test_failures();
    test_merge();
    test_hls();
    test_concurrent_fragments();
    test_dash();
    test_ism();
    test_mhtml();
    test_postprocess_options();
    test_metadata_actions();
    test_chapter_options();
    test_xattrs();
    test_comments();
    test_check_formats();
    test_extra_files();
    test_sections();
    test_downloaders();
    test_external_downloaders();
    test_local_urls();
    make_real_media();
    if (have_ffmpeg) {
        test_postprocess_merge();
        test_postprocess_audio();
        test_postprocess_embed();
        test_postprocess_chapters();
    }
    mmrl_destroy(instance);
    for (i = 0; i < REAL_MEDIA_COUNT; ++i) free(real_media[i].data.data);
    if (failures) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    printf("download tests passed\n");
    return 0;
}
