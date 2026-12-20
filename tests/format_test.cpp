/*
 * Format sorting and selection tests. Most cases come from the examples in
 * yt-dlp's documentation and test suite, so MMRL picks what yt-dlp picks.
 */
#include <cstdio>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include "format_select.hpp"
#include "internal.hpp"

using mmrl::FormatEntry;
using mmrl::Value;

namespace {

int failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

struct Field {
    const char *key;
    Value value;
    Field(const char *k, const char *s) : key(k), value(Value::string(s)) {}
    Field(const char *k, int n) : key(k), value(Value::integer(n)) {}
    Field(const char *k, double n) : key(k), value(Value::number(n)) {}
    Field(const char *k, bool b) : key(k), value(Value::boolean(b)) {}
};

Value format(std::initializer_list<Field> fields) {
    Value f = Value::object();
    f.set("url", Value::string("https://media.example/x"));
    f.set("protocol", Value::string("https"));
    for (const Field &field : fields) f.set(field.key, field.value);
    return f;
}

struct Case {
    std::vector<FormatEntry> sorted;

    Case(std::vector<Value> formats, mmrl::SortOptions sort = {}) {
        for (std::size_t i = 0; i < formats.size(); ++i) sorted.push_back(FormatEntry{std::move(formats[i]), i});
        mmrl::sort_formats(sorted, sort);
    }

    /* The selected format ids joined with ",", "ERROR" for a bad selector, or "" when nothing matches. */
    std::string pick(const std::string &spec, mmrl::SelectOptions options = {}) const {
        try {
            std::string out;
            for (const mmrl::Selected &s : mmrl::select_formats(sorted, spec, options)) {
                if (!out.empty()) out += ',';
                const Value *id = s.format.find("format_id");
                out += id ? id->as_string() : "?";
            }
            return out;
        } catch (const mmrl::Error &) {
            return "ERROR";
        }
    }

    std::string merged_ext(const std::string &spec, mmrl::SelectOptions options = {}) const {
        auto picks = mmrl::select_formats(sorted, spec, options);
        if (picks.empty()) return "";
        const Value *ext = picks[0].format.find("ext");
        return ext ? ext->as_string() : "";
    }

    /* Best first. */
    std::string order() const {
        std::string out;
        for (auto it = sorted.rbegin(); it != sorted.rend(); ++it) {
            if (!out.empty()) out += ',';
            out += it->format.find("format_id")->as_string();
        }
        return out;
    }
};

mmrl::SortOptions sort_by(const char *items, bool prefer_free = false) {
    mmrl::SortOptions s;
    s.fields = mmrl::split_sort_string(items);
    s.prefer_free = prefer_free;
    return s;
}

void test_basic_selection() {
    Case c({
        format({{"format_id", "35"}, {"ext", "mp4"}, {"preference", 0}}),
        format({{"format_id", "example-with-dashes"}, {"ext", "webm"}, {"preference", 1}}),
        format({{"format_id", "45"}, {"ext", "webm"}, {"preference", 2}}),
        format({{"format_id", "47"}, {"ext", "webm"}, {"preference", 3}}),
        format({{"format_id", "2"}, {"ext", "flv"}, {"preference", 4}}),
    });
    CHECK(c.pick("20/47") == "47");
    CHECK(c.pick("20/71/worst") == "35");
    CHECK(c.pick("bestvideo*+bestaudio/best") == "2");
    CHECK(c.pick("webm/mp4") == "47");
    CHECK(c.pick("3gp/40/mp4") == "35");
    CHECK(c.pick("example-with-dashes") == "example-with-dashes");
    CHECK(c.pick("b.2") == "47");
    CHECK(c.pick("w.2") == "example-with-dashes");
    CHECK(c.pick("b.9") == "");
    CHECK(c.pick("all") == "2,47,45,example-with-dashes,35");
    CHECK(c.pick("35,47") == "35,47");
    CHECK(c.pick("(35/47),2") == "35,2");

}

void test_audio() {
    Case c({
        format({{"format_id", "audio-low"}, {"ext", "webm"}, {"preference", 1}, {"vcodec", "none"}}),
        format({{"format_id", "audio-mid"}, {"ext", "webm"}, {"preference", 2}, {"vcodec", "none"}}),
        format({{"format_id", "audio-high"}, {"ext", "flv"}, {"preference", 3}, {"vcodec", "none"}}),
        format({{"format_id", "vid"}, {"ext", "mp4"}, {"preference", 4}}),
    });
    CHECK(c.pick("bestaudio") == "audio-high");
    CHECK(c.pick("worstaudio") == "audio-low");

    Case video_only({
        format({{"format_id", "vid-low"}, {"ext", "mp4"}, {"preference", 1}}),
        format({{"format_id", "vid-high"}, {"ext", "mp4"}, {"preference", 2}}),
    });
    CHECK(video_only.pick("bestaudio/worstaudio/best") == "vid-high");
}

void test_audio_exts() {
    std::vector<Value> formats = {
        format({{"format_id", "mp3-64"}, {"ext", "mp3"}, {"abr", 64}, {"vcodec", "none"}}),
        format({{"format_id", "ogg-64"}, {"ext", "ogg"}, {"abr", 64}, {"vcodec", "none"}}),
        format({{"format_id", "aac-64"}, {"ext", "aac"}, {"abr", 64}, {"vcodec", "none"}}),
        format({{"format_id", "mp3-32"}, {"ext", "mp3"}, {"abr", 32}, {"vcodec", "none"}}),
        format({{"format_id", "aac-32"}, {"ext", "aac"}, {"abr", 32}, {"vcodec", "none"}}),
    };
    Case c(formats);
    CHECK(c.pick("best") == "aac-64");
    CHECK(c.pick("mp3") == "mp3-64");
    Case free(formats, sort_by("", true));
    /* yt-dlp 2026.12.12 picks aac-64 here too: the acodec it fills from ext ranks aac above an unknown codec. */
    CHECK(free.pick("best") == "aac-64");
    CHECK(free.pick("mp3") == "mp3-64");
}

void test_video() {
    Case c({
        format({{"format_id", "dash-video-low"}, {"ext", "mp4"}, {"preference", 1}, {"acodec", "none"}}),
        format({{"format_id", "dash-video-high"}, {"ext", "mp4"}, {"preference", 2}, {"acodec", "none"}}),
        format({{"format_id", "vid"}, {"ext", "mp4"}, {"preference", 3}}),
    });
    CHECK(c.pick("bestvideo") == "dash-video-high");
    CHECK(c.pick("worstvideo") == "dash-video-low");
    CHECK(c.pick("bestvideo[format_id^=dash][format_id$=low]") == "dash-video-low");

    Case dot({format({{"format_id", "vid-vcodec-dot"}, {"ext", "mp4"}, {"preference", 1}, {"vcodec", "avc1.123456"}, {"acodec", "none"}})});
    CHECK(dot.pick("bestvideo[vcodec=avc1.123456]") == "vid-vcodec-dot");
}

void test_string_ops() {
    Case c({
        format({{"format_id", "abc-cba"}, {"ext", "mp4"}}),
        format({{"format_id", "zxc-cxz"}, {"ext", "webm"}}),
    });
    CHECK(c.pick("[format_id=abc-cba]") == "abc-cba");
    CHECK(c.pick("[format_id!=abc-cba]") == "zxc-cxz");
    CHECK(c.pick("[format_id!=abc-cba][format_id!=zxc-cxz]") == "");
    CHECK(c.pick("[format_id^=abc]") == "abc-cba");
    CHECK(c.pick("[format_id!^=abc]") == "zxc-cxz");
    CHECK(c.pick("[format_id$=cba]") == "abc-cba");
    CHECK(c.pick("[format_id!$=cba]") == "zxc-cxz");
    CHECK(c.pick("[format_id*=bc-cb]") == "abc-cba");
    CHECK(c.pick("[format_id!*=bc-cb]") == "zxc-cxz");
    CHECK(c.pick("[format_id~='\\w{3}-\\w{3}']") == "abc-cba");
    CHECK(c.pick("[format_id~=x]") == "zxc-cxz");
    CHECK(c.pick("[format_id!~=x]") == "abc-cba");
    CHECK(c.pick("[format_id = 'zxc-cxz']") == "zxc-cxz");
    CHECK(c.pick("[language=en]") == "");
    CHECK(c.pick("[language=?en]") == "abc-cba");
}

std::vector<Value> youtube_like() {
    return {
        format({{"format_id", "137"}, {"ext", "mp4"}, {"vcodec", "avc1.640028"}, {"acodec", "none"}, {"height", 1080}, {"width", 1920}, {"tbr", 4000.0}, {"filesize", 50000000}}),
        format({{"format_id", "140"}, {"ext", "m4a"}, {"vcodec", "none"}, {"acodec", "mp4a.40.2"}, {"abr", 128.0}, {"language", "en"}}),
        format({{"format_id", "18"}, {"ext", "mp4"}, {"vcodec", "avc1.42001E"}, {"acodec", "mp4a.40.2"}, {"height", 360}, {"width", 640}, {"tbr", 600.0}}),
        format({{"format_id", "248"}, {"ext", "webm"}, {"vcodec", "vp9"}, {"acodec", "none"}, {"height", 1080}, {"width", 1920}, {"tbr", 3000.0}}),
        format({{"format_id", "251"}, {"ext", "webm"}, {"vcodec", "none"}, {"acodec", "opus"}, {"abr", 160.0}, {"language", "en"}}),
        format({{"format_id", "136"}, {"ext", "mp4"}, {"vcodec", "avc1.4d401f"}, {"acodec", "none"}, {"height", 720}, {"width", 1280}, {"tbr", 2000.0}, {"filesize", 20000000}}),
    };
}

void test_merging() {
    Case c(youtube_like());
    CHECK(c.pick("bestvideo*+bestaudio/best") == "248+251");
    CHECK(c.merged_ext("bestvideo*+bestaudio/best") == "webm");
    CHECK(c.pick("137+140") == "137+140");
    CHECK(c.merged_ext("137+140") == "mp4");
    CHECK(c.merged_ext("137+251") == "mkv");
    mmrl::SelectOptions mp4;
    mp4.merge_output = {"mp4"};
    CHECK(c.merged_ext("137+251", mp4) == "mp4");
    mmrl::SelectOptions mkv;
    mkv.merge_output = {"mkv"};
    CHECK(c.merged_ext("137+140", mkv) == "mkv");

    CHECK(c.pick("bv[height<=360]") == "");
    CHECK(c.pick("b[height<=360]") == "18");
    CHECK(c.pick("bv*[height<=360]") == "18");
    CHECK(c.pick("best") == "18");
    CHECK(c.pick("(mp4,webm)") == "18");
    CHECK(c.pick("bv+ba,b") == "248+251,18");
    CHECK(c.pick("ba[acodec^=mp4a]") == "140");
    CHECK(c.pick("bv[ext=mp4]+ba[ext=m4a]/b") == "137+140");
    CHECK(c.pick("bv[height<=720][ext=mp4]+ba[ext=m4a]") == "136+140");
    CHECK(c.pick("bv.2") == "137");
    CHECK(c.pick("b.2") == "");
    CHECK(c.pick("bv[filesize<30M]") == "136");
    CHECK(c.pick("bv[filesize>30MiB]") == "137");
    CHECK(c.pick("bv[filesize<30M]/bv") == "136");
    CHECK(c.pick("bv[fps>?30]") == "248");
    CHECK(c.pick("bv[fps>30]") == "");

    /* Two video streams are not merged unless multistreams are on. */
    CHECK(c.pick("137+248") == "137");
    mmrl::SelectOptions multi;
    multi.allow_multiple_video = true;
    multi.allow_multiple_audio = true;
    CHECK(c.pick("137+248", multi) == "137+248");
    CHECK(c.merged_ext("137+248", multi) == "mkv");
    CHECK(c.pick("mergeall") == "248+251");
    CHECK(c.pick("mergeall", multi) == "248+137+136+18+251+140");

    auto picks = mmrl::select_formats(c.sorted, "137+140", {});
    CHECK(picks.size() == 1 && picks[0].streams.size() == 2);
    const Value *requested = picks[0].format.find("requested_formats");
    CHECK(requested && requested->items().size() == 2);
    const Value *height = picks[0].format.find("height");
    CHECK(height && height->as_int() == 1080);
    const Value *acodec = picks[0].format.find("acodec");
    CHECK(acodec && acodec->as_string() == "mp4a.40.2");
    const Value *size = picks[0].format.find("filesize_approx");
    CHECK(size && size->as_int() == 50000000);
}

void test_incomplete_formats() {
    /* Only video-only formats: "best" falls back to them, "bv*+ba" finds no audio. */
    Case c({
        format({{"format_id", "v1"}, {"ext", "mp4"}, {"height", 480}, {"acodec", "none"}}),
        format({{"format_id", "v2"}, {"ext", "mp4"}, {"height", 720}, {"acodec", "none"}}),
    });
    CHECK(c.pick("best") == "v2");
    CHECK(c.pick("worst") == "v1");
    CHECK(c.pick("bestvideo*+bestaudio/best") == "v2");

    /* No merged format: a video extension falls back to separate streams. */
    Case separate({
        format({{"format_id", "v"}, {"ext", "mp4"}, {"height", 720}, {"acodec", "none"}}),
        format({{"format_id", "a"}, {"ext", "m4a"}, {"vcodec", "none"}}),
    });
    CHECK(separate.pick("mp4") == "v");
    CHECK(separate.pick("best") == "");
}

void test_drm_never_selected() {
    Case c({
        format({{"format_id", "clear"}, {"ext", "mp4"}, {"height", 360}}),
        format({{"format_id", "locked"}, {"ext", "mp4"}, {"height", 1080}, {"has_drm", true}}),
    });
    CHECK(c.pick("best") == "clear");
    CHECK(c.pick("locked") == "");
    CHECK(c.pick("all") == "clear");
}

void test_sorting() {
    std::vector<Value> formats = {
        format({{"format_id", "360"}, {"ext", "mp4"}, {"height", 360}, {"width", 640}, {"tbr", 500.0}}),
        format({{"format_id", "1080"}, {"ext", "mp4"}, {"height", 1080}, {"width", 1920}, {"tbr", 4000.0}}),
        format({{"format_id", "720"}, {"ext", "mp4"}, {"height", 720}, {"width", 1280}, {"tbr", 2000.0}}),
        format({{"format_id", "720w"}, {"ext", "webm"}, {"height", 720}, {"width", 1280}, {"tbr", 2500.0}}),
    };
    /* Bitrate comes before the extension in the default order, so 720w beats 720. */
    CHECK(Case(formats).order() == "1080,720w,720,360");
    /* A limit prefers values up to it, then the rest from the nearest. */
    CHECK(Case(formats, sort_by("res:720")).order() == "720w,720,360,1080");
    CHECK(Case(formats, sort_by("+res")).order() == "360,720w,720,1080");
    CHECK(Case(formats, sort_by("res~800")).order() == "720w,720,1080,360");
    CHECK(Case(formats, sort_by("ext")).order() == "1080,720,360,720w");
    CHECK(Case(formats, sort_by("res,br")).order() == "1080,720w,720,360");
    CHECK(Case(formats, sort_by("res,+br")).order() == "1080,720,720w,360");
    CHECK(Case(formats, sort_by("ext:webm")).order() == "720w,1080,720,360");
    CHECK(Case(formats, {}).pick("b") == "1080");
    CHECK(Case(formats, sort_by("res:720")).pick("b") == "720w");

    /* Codec preference: av1 over vp9 over h264 at the same resolution. */
    Case codecs({
        format({{"format_id", "h264"}, {"ext", "mp4"}, {"height", 720}, {"vcodec", "avc1.4d401f"}}),
        format({{"format_id", "av1"}, {"ext", "mp4"}, {"height", 720}, {"vcodec", "av01.0.05M.08"}}),
        format({{"format_id", "vp9"}, {"ext", "webm"}, {"height", 720}, {"vcodec", "vp09.00.40.08"}}),
    });
    CHECK(codecs.order() == "av1,vp9,h264");
    CHECK(Case({codecs.sorted[0].format, codecs.sorted[1].format, codecs.sorted[2].format}, sort_by("vcodec:h264")).order() == "h264,vp9,av1");

    /* Language preference and quality come before resolution. */
    Case lang({
        format({{"format_id", "fr"}, {"ext", "mp4"}, {"height", 1080}, {"language_preference", -1}}),
        format({{"format_id", "en"}, {"ext", "mp4"}, {"height", 480}, {"language_preference", 10}}),
    });
    CHECK(lang.order() == "en,fr");

    /* Hidden formats (preference below -1000) sort last even when forced. */
    Case hidden({
        format({{"format_id", "hidden"}, {"ext", "mp4"}, {"height", 2160}, {"preference", -5000}}),
        format({{"format_id", "shown"}, {"ext", "mp4"}, {"height", 360}}),
    });
    CHECK(hidden.order() == "shown,hidden");

    /* HDR beats SDR by default, but not past the default hdr:12 limit. */
    Case hdr({
        format({{"format_id", "sdr"}, {"ext", "mp4"}, {"height", 1080}, {"dynamic_range", "SDR"}}),
        format({{"format_id", "hdr10"}, {"ext", "mp4"}, {"height", 1080}, {"dynamic_range", "HDR10"}}),
        format({{"format_id", "dv"}, {"ext", "mp4"}, {"height", 1080}, {"dynamic_range", "DV"}}),
    });
    CHECK(hdr.order() == "hdr10,sdr,dv");
    CHECK(Case({hdr.sorted[0].format, hdr.sorted[1].format, hdr.sorted[2].format}, sort_by("hdr")).order() == "dv,hdr10,sdr");

    bool threw = false;
    try {
        Case bad(formats, sort_by("res;720"));
    } catch (const mmrl::Error &e) {
        threw = e.status() == MMRL_ERR_INVALID_ARGUMENT;
    }
    CHECK(threw);
}

void test_syntax_errors() {
    Case c(youtube_like());
    for (const char *bad : {"bv+", "+ba", "(b", "b)", "b[height>]", ",b", "/b", "b[height<abc]",
                            "b[", "b]", "b(ba)", "b[format_id~='(']", "b[height<1Q]"}) {
        if (c.pick(bad) != "ERROR") {
            std::fprintf(stderr, "selector \"%s\" should have been rejected\n", bad);
            ++failures;
        }
    }
    CHECK(c.pick(" bv + ba / b ") == "248+251");
    /* yt-dlp accepts a trailing "/" or ",", and fields it has no setting for. */
    CHECK(c.pick("b/") == "18");
    CHECK(c.pick("b,") == "18");
    CHECK(Case(youtube_like(), sort_by("bogus")).pick("b") == "18");
    CHECK(c.pick("[height=360]") == "18");
    CHECK(c.pick("(bv,ba)[ext=mp4]") == "137");
}

void test_compatible_ext() {
    Value v = format({{"ext", "mp4"}, {"vcodec", "avc1.64001F"}, {"acodec", "none"}});
    Value a = format({{"ext", "m4a"}, {"vcodec", "none"}, {"acodec", "mp4a.40.2"}});
    Value w = format({{"ext", "webm"}, {"vcodec", "vp9"}, {"acodec", "none"}});
    Value o = format({{"ext", "webm"}, {"vcodec", "none"}, {"acodec", "opus"}});
    CHECK(mmrl::compatible_ext({&v, &a}, {}) == "mp4");
    CHECK(mmrl::compatible_ext({&w, &o}, {}) == "webm");
    CHECK(mmrl::compatible_ext({&v, &o}, {}) == "mkv");
    CHECK(mmrl::compatible_ext({&w, &a}, {"webm", "mkv"}) == "mkv");
    CHECK(mmrl::compatible_ext({&v, &a}, {"webm", "mkv"}) == "mkv");
    CHECK(mmrl::compatible_ext({&v, &a}, {"mov"}) == "mov");
}

}  // namespace

int main() {
    test_basic_selection();
    test_audio();
    test_audio_exts();
    test_video();
    test_string_ops();
    test_merging();
    test_incomplete_formats();
    test_drm_never_selected();
    test_sorting();
    test_syntax_errors();
    test_compatible_ext();
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("format tests passed\n");
    return 0;
}
