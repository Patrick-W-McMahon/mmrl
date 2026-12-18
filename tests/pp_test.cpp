/*
 * Post-processing tests. The cases in tests/fixtures/pp_vectors.json were
 * written by yt-dlp itself (tests/tools/gen_pp_vectors.py): each one runs a
 * yt-dlp postprocessor against a fake ffmpeg and records what it asked
 * ffmpeg to do. Here the same postprocessors run against the same fake, and
 * must ask for the same commands, print the same messages, leave the same
 * files and hand back the same info dict.
 */
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "ffmpeg.hpp"
#include "shlex.hpp"
#include "fileutil.hpp"
#include "internal.hpp"
#include "process.hpp"
#include "value.hpp"

namespace fs = std::filesystem;
using mmrl::Value;

namespace {

int failures = 0;
int checked = 0;

void fail(const std::string &what, const std::string &name, const std::string &expected, const std::string &got) {
    ++failures;
    if (failures <= 60) {
        std::fprintf(stderr, "%s mismatch in [%s]\n  expected: %s\n  got:      %s\n", what.c_str(), name.c_str(),
                     expected.c_str(), got.c_str());
    }
}

std::string json(const Value &v) {
    std::string out;
    mmrl::write_json(v, out);
    return out;
}

std::string str(const Value &obj, const char *key, const std::string &fallback = "") {
    const Value *v = obj.find(key);
    return v && v->is_string() ? v->as_string() : fallback;
}

bool flag(const Value &obj, const char *key, bool fallback = false) {
    const Value *v = obj.find(key);
    return v && v->type() == Value::Type::Bool ? v->as_bool() : fallback;
}

std::string replace_all(std::string s, const std::string &from, const std::string &to) {
    if (from.empty()) return s;
    for (std::size_t pos = 0; (pos = s.find(from, pos)) != std::string::npos; pos += to.size()) s.replace(pos, from.size(), to);
    return s;
}

Value map_strings(const Value &v, const std::string &from, const std::string &to) {
    switch (v.type()) {
        case Value::Type::String: return Value::string(replace_all(v.as_string(), from, to));
        case Value::Type::Array: {
            Value out = Value::array();
            for (const Value &i : v.items()) out.push(map_strings(i, from, to));
            return out;
        }
        case Value::Type::Object: {
            Value out = Value::object();
            for (const auto &m : v.members()) out.set(replace_all(m.first, from, to), map_strings(m.second, from, to));
            return out;
        }
        default: return v;
    }
}

/* Compares two JSON values, ignoring the order of object keys and whether a number is an int. */
bool same(const Value &a, const Value &b) {
    if (a.is_number() && b.is_number()) return a.as_double() == b.as_double();
    if (a.type() != b.type()) return false;
    switch (a.type()) {
        case Value::Type::Null: return true;
        case Value::Type::Bool: return a.as_bool() == b.as_bool();
        case Value::Type::String: return a.as_string() == b.as_string();
        case Value::Type::Array: {
            if (a.items().size() != b.items().size()) return false;
            for (std::size_t i = 0; i < a.items().size(); ++i) {
                if (!same(a.items()[i], b.items()[i])) return false;
            }
            return true;
        }
        case Value::Type::Object: {
            if (a.members().size() != b.members().size()) return false;
            for (const auto &m : a.members()) {
                const Value *o = b.find(m.first);
                if (!o || !same(m.second, *o)) return false;
            }
            return true;
        }
        default: return false;
    }
}

Value strings(const std::vector<std::string> &list) {
    Value out = Value::array();
    for (const auto &s : list) out.push(Value::string(s));
    return out;
}

std::vector<std::string> to_strings(const Value &v) {
    std::vector<std::string> out;
    for (const Value &i : v.items()) out.push_back(i.as_string());
    return out;
}

std::string after_file_prefix(const std::string &arg) { return arg.rfind("file:", 0) == 0 ? arg.substr(5) : arg; }

std::string base_name(const std::string &path) {
    std::size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string read_file(const std::string &path) {
    std::ifstream in(mmrl::path_from_utf8(path), std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

/* The fake ffmpeg and ffprobe that gen_pp_vectors.py describes. */
struct Fake {
    const Value &c;
    Value commands = Value::array();
    Value meta = Value::array();

    mmrl::ProcessResult operator()(const std::vector<std::string> &cmd) {
        commands.push(strings(cmd));
        mmrl::ProcessResult r;
        r.started = true;
        r.exit_code = 0;
        if (cmd[0] == "ffprobe") {
            if (std::find(cmd.begin(), cmd.end(), "-print_format") != cmd.end()) {
                const Value *pj = c.find("probe_json");
                if (pj && pj->is_object()) r.out = str(*pj, base_name(after_file_prefix(cmd.back())).c_str(), "{}");
                else r.out = str(c, "probe_json", "{}");
                return r;
            }
            const Value *probe = c.find("probe");
            std::string name = base_name(after_file_prefix(cmd.back()));
            if (probe) r.out = str(*probe, name.c_str(), str(*probe, "*"));
            return r;
        }
        if (cmd.size() == 3 && cmd[1] == "-i") {
            r.err = str(c, "ffmpeg_i");
            r.exit_code = 1;
            return r;
        }
        for (std::size_t i = 0; i + 1 < cmd.size(); ++i) {
            const std::string &next = cmd[i + 1];
            if (cmd[i] == "-i" && next.size() >= 5 && next.compare(next.size() - 5, 5, ".meta") == 0) {
                meta.push(Value::string(read_file(after_file_prefix(next))));
            }
        }
        if (const Value *f = c.find("fail")) {
            r.err = str(*f, "err");
            r.exit_code = static_cast<int>(f->find("code")->as_double());
            return r;
        }
        std::ofstream out(mmrl::path_from_utf8(after_file_prefix(cmd.back())), std::ios::binary);
        out << "x";
        return r;
    }
};

void check_case(const Value &c, const fs::path &root, int index) {
    const std::string name = str(c, "name");
    fs::path dir_path = root / ("case" + std::to_string(index));
    fs::create_directories(dir_path);
    const std::string dir = mmrl::path_to_utf8(dir_path);
    const Value *contents = c.find("contents");
    for (const Value &f : c.find("files")->items()) {
        std::ofstream out(dir_path / mmrl::path_from_utf8(f.as_string()), std::ios::binary);
        const Value *text = contents ? contents->find(f.as_string()) : nullptr;
        out << (text ? text->as_string() : std::string("media"));
    }

    const Value &tools = *c.find("tools");
    mmrl::pp::Context ctx;
    ctx.tools.paths["ffmpeg"] = "ffmpeg";
    ctx.tools.basename = "ffmpeg";
    ctx.tools.version = str(tools, "version");
    ctx.tools.fdk = flag(tools, "fdk");
    ctx.tools.setts = flag(tools, "setts");
    ctx.tools.needs_adtstoasc = flag(tools, "needs_adtstoasc");
    if (flag(tools, "probe", true)) {
        ctx.tools.paths["ffprobe"] = "ffprobe";
        ctx.tools.probe_basename = "ffprobe";
        ctx.tools.probe_version = "6.1.1";
    }
    Fake fake{c};
    ctx.run = [&fake](const std::vector<std::string> &cmd) { return fake(cmd); };
    Value logs = Value::array();
    ctx.log = [&logs](mmrl::pp::Level level, const std::string &msg) {
        if (level == mmrl::pp::Level::Debug) return;
        Value entry = Value::array();
        entry.push(Value::string(level == mmrl::pp::Level::Info ? "info" : "warning"));
        entry.push(Value::string(msg));
        logs.push(std::move(entry));
    };
    if (const Value *ppa = c.find("ppa")) {
        for (const Value &p : ppa->items()) mmrl::pp::add_postprocessor_args(ctx.pp_args, p.as_string());
    }
    mmrl::pp::finish_postprocessor_args(ctx.pp_args);
    ctx.keep_video = flag(c, "keep_video");
    ctx.no_post_overwrites = flag(c, "no_post_overwrites");
    ctx.infojson_temp_name = [&dir](const Value &) { return dir + "/Clip [abc].info.json.temp"; };
    /* The generator's -o "DIR/%(title)s [%(id)s].%(ext)s". */
    ctx.prepare_filename = [&dir](const Value &fields, const std::string &) {
        auto field = [&](const char *key) {
            const Value *v = fields.find(key);
            if (!v || v->type() == Value::Type::Null) return std::string("NA");
            return v->is_string() ? v->as_string() : json(*v);
        };
        return dir + "/" + field("title") + " [" + field("id") + "]." + field("ext");
    };
    ctx.write_infojson = [](const Value &, const std::string &path) {
        std::ofstream out(mmrl::path_from_utf8(path), std::ios::binary);
        out << "{}";
    };

    Value info = map_strings(*c.find("info"), "{DIR}", dir);
    static const Value empty = Value::object();
    const Value *args_v = c.find("args");
    const Value &args = args_v ? *args_v : empty;
    const std::string pp = str(c, "pp");

    Value got = Value::object();
    try {
        mmrl::pp::Files files;
        if (pp == "Merger") files = mmrl::pp::merger(ctx, info);
        else if (pp == "FixupStretched") files = mmrl::pp::fixup_stretched(ctx, info);
        else if (pp == "FixupM4a") files = mmrl::pp::fixup_m4a(ctx, info);
        else if (pp == "FixupM3u8") files = mmrl::pp::fixup_m3u8(ctx, info);
        else if (pp == "FixupTimestamp") {
            const Value *trim = args.find("trim");
            files = mmrl::pp::fixup_timestamp(ctx, info, trim ? trim->as_double() : 0.001);
        } else if (pp == "FixupDuration") files = mmrl::pp::fixup_duration(ctx, info);
        else if (pp == "FixupDuplicateMoov") files = mmrl::pp::fixup_duplicate_moov(ctx, info);
        else if (pp == "ExtractAudio") {
            std::optional<double> quality;
            if (const Value *q = args.find("quality")) quality = q->as_double();
            files = mmrl::pp::extract_audio(ctx, info, str(args, "codec", "best"), quality);
        } else if (pp == "VideoRemuxer") files = mmrl::pp::video_remuxer(ctx, info, str(args, "mapping"));
        else if (pp == "VideoConvertor") files = mmrl::pp::video_convertor(ctx, info, str(args, "mapping"));
        else if (pp == "Metadata") {
            mmrl::pp::InfoJson add_infojson = mmrl::pp::InfoJson::No;
            if (const Value *j = args.find("add_infojson")) {
                if (j->is_string()) add_infojson = mmrl::pp::InfoJson::IfExists;
                else if (j->as_bool()) add_infojson = mmrl::pp::InfoJson::Yes;
            }
            files = mmrl::pp::embed_metadata(ctx, info, flag(args, "add_metadata", true), flag(args, "add_chapters", true),
                                             add_infojson);
        } else if (pp == "SubtitlesConvertor") files = mmrl::pp::subtitles_convertor(ctx, info, str(args, "format"));
        else if (pp == "EmbedSubtitle") files = mmrl::pp::embed_subtitle(ctx, info, flag(args, "already_have"));
        else if (pp == "ThumbnailsConvertor") files = mmrl::pp::thumbnails_convertor(ctx, info, str(args, "mapping"));
        else if (pp == "EmbedThumbnail") files = mmrl::pp::embed_thumbnail(ctx, info, flag(args, "already_have"));
        else if (pp == "Concat") files = mmrl::pp::concat_playlist(ctx, info, flag(args, "only_multi_video"));
        else {
            fail("postprocessor", name, "a known postprocessor", pp);
            return;
        }
        got.set("files_to_delete", strings(files));
        got.set("info", info);
    } catch (const mmrl::pp::PostProcessingError &e) {
        got.set("error", Value::string(e.message));
    } catch (const std::exception &e) {
        got.set("error", Value::string(std::string("<exception: ") + e.what() + ">"));
    }
    got.set("commands", fake.commands);
    got.set("logs", logs);
    got.set("meta", fake.meta);
    std::vector<std::string> listing;
    for (const auto &entry : fs::directory_iterator(dir_path)) listing.push_back(mmrl::path_to_utf8(entry.path().filename()));
    std::sort(listing.begin(), listing.end());
    got.set("dir", strings(listing));
    got = map_strings(got, dir, "{DIR}");

    Value expect = *c.find("expect");
    if (const Value *own = c.find("mmrl_error")) {
        /* yt-dlp needs mutagen here; mmrl says what it doesn't support yet. */
        expect.set("error", *own);
    }
    for (const char *key : {"error", "files_to_delete", "info", "commands", "logs", "meta", "dir"}) {
        const Value *e = expect.find(key);
        const Value *g = got.find(key);
        ++checked;
        if (!e && !g) continue;
        if (!e || !g || !same(*e, *g)) fail(key, name, e ? json(*e) : "(none)", g ? json(*g) : "(none)");
    }
}

void check_units(const Value &u) {
    for (const Value &row : u.find("shlex_split")->items()) {
        const std::string &in = row.items()[0].as_string();
        Value got;
        try {
            got = strings(mmrl::shlex_split(in));
        } catch (const mmrl::Error &) {
            got = Value();
        }
        ++checked;
        if (!same(got, row.items()[1])) fail("shlex_split", in, json(row.items()[1]), json(got));
    }
    for (const Value &row : u.find("shell_quote")->items()) {
        std::string got = mmrl::shell_quote(to_strings(row.items()[0]));
        ++checked;
        if (got != row.items()[1].as_string()) fail("shell_quote", json(row.items()[0]), row.items()[1].as_string(), got);
    }
    for (const Value &row : u.find("windows_command_line")->items()) {
        std::string got = mmrl::windows_command_line(to_strings(row.items()[0]));
        ++checked;
        if (got != row.items()[1].as_string()) {
            fail("windows_command_line", json(row.items()[0]), row.items()[1].as_string(), got);
        }
    }
    for (const Value &row : u.find("resolve_mapping")->items()) {
        auto r = mmrl::pp::resolve_mapping(row.items()[0].as_string(), row.items()[1].as_string());
        Value got = Value::array();
        got.push(r.first ? Value::string(*r.first) : Value());
        got.push(r.second.empty() ? Value() : Value::string(r.second));
        ++checked;
        if (!same(got, row.items()[2])) fail("resolve_mapping", json(row), json(row.items()[2]), json(got));
    }
    for (const Value &row : u.find("short2long")->items()) {
        auto r = mmrl::pp::short2long(row.items()[0].as_string());
        Value got = r ? Value::string(*r) : Value();
        ++checked;
        if (!same(got, row.items()[1])) fail("short2long", row.items()[0].as_string(), json(row.items()[1]), json(got));
    }
    for (const Value &row : u.find("dfxp2srt")->items()) {
        const std::string &in = row.items()[0].as_string();
        Value got;
        try {
            got = Value::string(mmrl::pp::dfxp2srt(in));
        } catch (const mmrl::pp::PostProcessingError &) {
            got = Value();
        }
        ++checked;
        if (!same(got, row.items()[1])) fail("dfxp2srt", in, json(row.items()[1]), json(got));
    }
    for (const Value &row : u.find("versions")->items()) {
        std::string got = mmrl::pp::version_from_output(row.items()[0].as_string());
        ++checked;
        if (got != row.items()[1].as_string()) fail("version", row.items()[0].as_string(), row.items()[1].as_string(), got);
    }
    for (const Value &row : u.find("outdated")->items()) {
        bool got = mmrl::pp::is_outdated_version(row.items()[0].as_string(), row.items()[1].as_string(),
                                                 row.items()[2].as_bool());
        ++checked;
        if (got != row.items()[3].as_bool()) fail("is_outdated_version", json(row), json(row.items()[3]), got ? "true" : "false");
    }
    for (const Value &row : u.find("extensions")->items()) {
        const std::string &n = row.items()[0].as_string(), &ext = row.items()[1].as_string(), &real = row.items()[2].as_string();
        Value got = Value::array();
        for (int which = 0; which < 2; ++which) {
            try {
                got.push(Value::string(which == 0 ? mmrl::pp::prepend_extension(n, ext, real)
                                                  : mmrl::pp::replace_extension(n, ext, real)));
            } catch (const mmrl::pp::PostProcessingError &) {
                got.push(Value());
            }
        }
        Value want = Value::array();
        want.push(row.items()[3]);
        want.push(row.items()[4]);
        ++checked;
        if (!same(got, want)) fail("extensions", json(row), json(want), json(got));
    }
}

/* Pure helpers that need no vectors. */
void check_helpers() {
    auto expect = [](bool ok, const char *what) {
        ++checked;
        if (!ok) fail("helper", what, "true", "false");
    };
    expect(mmrl::pp::ffmpeg_filename_argument("-") == "-", "stdout stays -");
    expect(mmrl::pp::ffmpeg_filename_argument("http://x/y") == "http://x/y", "urls are kept");
    expect(mmrl::pp::ffmpeg_filename_argument("a:b.mp4") == "file:a:b.mp4", "files get file:");
    expect(mmrl::pp::quote_for_ffmpeg("it's") == "'it'\\''s'", "quote_for_ffmpeg");
    expect(mmrl::pp::valid_audio_format("best") && mmrl::pp::valid_audio_format("aac>m4a/mp3") &&
               mmrl::pp::valid_audio_format("best>mp3") && mmrl::pp::valid_audio_format(" aac > m4a / mp3 ") &&
               !mmrl::pp::valid_audio_format("mp4") && !mmrl::pp::valid_audio_format("mp3/"),
           "valid_audio_format");
    expect(mmrl::pp::valid_remux_format("mkv") && mmrl::pp::valid_remux_format("webm>mkv/mp4") &&
               !mmrl::pp::valid_remux_format("exe"),
           "valid_remux_format");
    expect(mmrl::pp::valid_recode_format("avi") && mmrl::pp::valid_recode_format("mp3") &&
               !mmrl::pp::valid_recode_format("txt"),
           "valid_recode_format");

    std::map<std::string, std::vector<std::string>> args;
    mmrl::pp::add_postprocessor_args(args, "Merger+FFmpeg_o1:-a 'b c'");
    mmrl::pp::add_postprocessor_args(args, "-x");
    mmrl::pp::finish_postprocessor_args(args);
    expect(args.count("merger+ffmpeg_o1") && args["merger+ffmpeg_o1"] == std::vector<std::string>{"-a", "b c"},
           "named postprocessor args");
    expect(args.count("default") && args["default"] == std::vector<std::string>{"-x"} && !args.count("default-compat"),
           "unnamed postprocessor args");
}

/* The process runner, with CMake as the program it runs, since every build has it. */
void check_process() {
    auto expect = [](bool ok, const char *what) {
        ++checked;
        if (!ok) fail("process", what, "true", "false");
    };
    mmrl::ProcessResult r = mmrl::run_process({MMRL_TEST_CMAKE, "-E", "echo", "hello world"});
    expect(r.started && r.exit_code == 0 && r.out.rfind("hello world", 0) == 0, "stdout and exit code");
    r = mmrl::run_process({MMRL_TEST_CMAKE, "-E", "false"});
    expect(r.started && r.exit_code != 0, "a failing program");
    r = mmrl::run_process({MMRL_TEST_CMAKE, "-E", "no-such-command-xyz"});
    expect(r.started && r.exit_code != 0 && !r.err.empty(), "stderr");
    r = mmrl::run_process({"mmrl-no-such-program-xyz"});
    expect(!r.started || r.exit_code != 0, "a missing program");

    int polls = 0;
    auto start = std::chrono::steady_clock::now();
    r = mmrl::run_process({MMRL_TEST_CMAKE, "-E", "sleep", "20"}, [&polls]() { return ++polls >= 3; });
    auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    expect(r.started && polls >= 3 && seconds < 10, "stopping a running program");
}

}  // namespace

int main() {
    std::ifstream in(MMRL_TEST_FIXTURES "/pp_vectors.json", std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Value root;
    if (!mmrl::read_json(text, root)) {
        std::fprintf(stderr, "cannot read pp_vectors.json\n");
        return 1;
    }
    std::error_code ec;
    fs::path tmp = fs::temp_directory_path(ec) / "mmrl_pp_test";
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp);
    int index = 0;
    for (const Value &c : root.find("cases")->items()) check_case(c, tmp, index++);
    check_units(*root.find("units"));
    check_helpers();
    check_process();
    fs::remove_all(tmp, ec);
    std::printf("%d checks, %d failures\n", checked, failures);
    return failures ? 1 : 0;
}
