/*
 * Tests for the files written beside a video and the subtitle choice. The
 * cases in tests/fixtures/extras_vectors.json were written by yt-dlp itself
 * (tests/tools/gen_extras_vectors.py).
 */
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

#include "extras.hpp"
#include "fileutil.hpp"
#include "internal.hpp"
#include "value.hpp"

using mmrl::Value;

namespace {

int failures = 0;
int checked = 0;

std::string json(const Value &v) {
    std::string out;
    mmrl::write_json(v, out);
    return out;
}

void fail(const std::string &what, const std::string &name, const std::string &expected, const std::string &got) {
    ++failures;
    if (failures <= 60) {
        std::fprintf(stderr, "%s mismatch in [%s]\n  expected: %s\n  got:      %s\n", what.c_str(), name.c_str(),
                     expected.c_str(), got.c_str());
    }
}

/* Equal, with objects' keys in the same order. */
bool same(const Value &a, const Value &b) {
    if (a.is_number() && b.is_number()) return a.as_double() == b.as_double();
    if (a.type() != b.type()) return false;
    switch (a.type()) {
        case Value::Type::Null: return true;
        case Value::Type::Bool: return a.as_bool() == b.as_bool();
        case Value::Type::String: return a.as_string() == b.as_string();
        case Value::Type::Array:
        case Value::Type::Object: {
            bool obj = a.type() == Value::Type::Object;
            std::size_t n = obj ? a.members().size() : a.items().size();
            if (n != (obj ? b.members().size() : b.items().size())) return false;
            for (std::size_t i = 0; i < n; ++i) {
                if (obj) {
                    if (a.members()[i].first != b.members()[i].first) return false;
                    if (!same(a.members()[i].second, b.members()[i].second)) return false;
                } else if (!same(a.items()[i], b.items()[i])) {
                    return false;
                }
            }
            return true;
        }
        default: return false;
    }
}

void expect(const std::string &what, const std::string &name, const Value &expected, const Value &got) {
    ++checked;
    if (!same(expected, got)) fail(what, name, json(expected), json(got));
}

std::string str(const Value &obj, const char *key, const std::string &fallback = "") {
    const Value *v = obj.find(key);
    return v && v->is_string() ? v->as_string() : fallback;
}

bool flag(const Value &obj, const char *key) {
    const Value *v = obj.find(key);
    return v && v->type() == Value::Type::Bool && v->as_bool();
}

const char *level_name(mmrl::ExtrasLevel l) {
    switch (l) {
        case mmrl::ExtrasLevel::Info: return "info";
        case mmrl::ExtrasLevel::Warning: return "warning";
        default: return "debug";
    }
}

void run_subtitle_cases(const Value &cases) {
    for (const Value &c : cases.items()) {
        const std::string name = str(c, "name");
        const Value &p = *c.find("params");
        mmrl::SubtitleOptions o;
        o.write_subs = flag(p, "writesubtitles");
        o.write_auto_subs = flag(p, "writeautomaticsub");
        o.all_subs = flag(p, "allsubtitles");
        if (const Value *langs = p.find("subtitleslangs")) o.langs = mmrl::split_sub_langs(langs->as_string());
        if (const Value *f = p.find("subtitlesformat")) o.format = f->as_string();
        Value logs = Value::array();
        auto log = [&logs](mmrl::ExtrasLevel level, const std::string &msg) {
            if (level == mmrl::ExtrasLevel::Debug) return;
            Value line = Value::array();
            line.push(Value::string(level_name(level)));
            line.push(Value::string(msg));
            logs.push(std::move(line));
        };
        Value result, error;
        try {
            result = mmrl::select_subtitles("vid1", c.find("subtitles"), c.find("automatic_captions"), o, log);
        } catch (const mmrl::Error &e) {
            error = Value::string(e.what());
        }
        const Value *want_error = c.find("error");
        expect("error", name, want_error ? *want_error : Value(), error);
        if (!want_error) expect("result", name, *c.find("result"), result);
        expect("logs", name, *c.find("logs"), logs);
    }
}

namespace fs = std::filesystem;

std::string replace_all(std::string s, const std::string &from, const std::string &to) {
    if (from.empty()) return s;
    for (std::size_t at = 0; (at = s.find(from, at)) != std::string::npos; at += to.size()) s.replace(at, from.size(), to);
    return s;
}

/* Paths as the vectors write them: "/" between parts. */
std::string portable(const std::string &s) {
#ifdef _WIN32
    return replace_all(s, "\\", "/");
#else
    return s;
#endif
}

Value substitute(const Value &v, const std::string &dir) {
    if (v.is_string()) return Value::string(replace_all(v.as_string(), "{DIR}", dir));
    if (v.type() == Value::Type::Array) {
        Value out = Value::array();
        for (const Value &i : v.items()) out.push(substitute(i, dir));
        return out;
    }
    if (v.type() == Value::Type::Object) {
        Value out = Value::object();
        for (const auto &m : v.members()) out.set(m.first, substitute(m.second, dir));
        return out;
    }
    return v;
}

Value portable_value(const Value &v) {
    if (v.is_string()) return Value::string(portable(v.as_string()));
    if (v.type() == Value::Type::Array) {
        Value out = Value::array();
        for (const Value &i : v.items()) out.push(portable_value(i));
        return out;
    }
    if (v.type() == Value::Type::Object) {
        Value out = Value::object();
        for (const auto &m : v.members()) out.set(m.first, portable_value(m.second));
        return out;
    }
    return v;
}

std::string read_file(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void write_text(const fs::path &p, const std::string &s) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary);
    out << s;
}

void run_write_cases(const Value &cases) {
    int n = 0;
    for (const Value &c : cases.items()) {
        const std::string name = str(c, "name");
        const Value &p = *c.find("params");
#ifdef _WIN32
        if (name == "desktop name escapes") continue; /* Backslashes and tabs are not file name characters there. */
#endif
        fs::path root = fs::temp_directory_path() / ("mmrl-extras-" + std::to_string(n++));
        std::error_code ec;
        fs::remove_all(root, ec);
        fs::create_directories(root);
        const std::string dir = portable(mmrl::path_to_utf8(root));
        for (const auto &e : c.find("existing")->members()) write_text(root / mmrl::path_from_utf8(e.first), e.second.as_string());

        mmrl::OutputNaming naming;
        naming.home = mmrl::path_to_utf8(root);
        naming.templates["default"] = "%(title)s [%(id)s].%(ext)s";
        if (const Value *t = p.find("outtmpl")) {
            for (const auto &m : t->members()) naming.templates[m.first] = m.second.as_string();
        }
        if (const Value *paths = p.find("paths")) {
            for (const auto &m : paths->members()) naming.paths[m.first] = m.second.as_string();
        }
#ifdef _WIN32
        naming.windows = true;
        naming.template_options.windows_filenames = true;
#endif
        mmrl::ExtraFilesOptions o;
        o.write_description = flag(p, "writedescription");
        o.write_info_json = flag(p, "writeinfojson");
        if (const Value *clean = p.find("clean_infojson")) o.clean_info_json = clean->as_bool();
        o.write_thumbnail = flag(p, "writethumbnail");
        o.write_all_thumbnails = flag(p, "write_all_thumbnails");
        o.write_subs = flag(p, "writesubtitles") || flag(p, "writeautomaticsub");
        o.write_url_link = flag(p, "writeurllink");
        o.write_webloc_link = flag(p, "writewebloclink");
        o.write_desktop_link = flag(p, "writedesktoplink");
        if (const Value *ow = p.find("overwrites")) {
            o.overwrites = ow->as_bool() ? mmrl::Overwrites::Force : mmrl::Overwrites::Never;
        }
        o.epoch = 1700000000;
        o.version = "test";
        Value info = *c.find("info");
        o.output_path = [&](const std::string &type) { return mmrl::prepare_output_filename(info, type, naming); };
        const Value &bodies = *c.find("bodies");
        mmrl::ExtraFetcher fetch = [&](const std::string &url, const Value *) {
            mmrl::ExtraResponse r;
            const Value *b = bodies.find(url);
            if (!b || b->is_number()) {
                r.status = b ? static_cast<int>(b->as_int()) : 404;
            } else {
                r.status = 200;
                r.body = b->as_string();
            }
            return r;
        };
        Value logs = Value::array();
        auto log = [&logs](mmrl::ExtrasLevel level, const std::string &msg) {
            if (level == mmrl::ExtrasLevel::Debug) return;
            Value line = Value::array();
            line.push(Value::string(level_name(level)));
            line.push(Value::string(portable(msg)));
            logs.push(std::move(line));
        };
        Value error;
        try {
            std::string full = mmrl::prepare_output_filename(info, "", naming);
            std::string temp = mmrl::prepare_output_filename(info, "temp", naming);
            mmrl::ExtraFiles files = mmrl::write_extra_files(info, full, temp, o, fetch, log);
            fs::path abs_full = fs::absolute(mmrl::path_from_utf8(full)).lexically_normal();
            std::string final_dir = mmrl::path_to_utf8(abs_full.parent_path());
            const Value *skip = p.find("skip_download");
            bool downloaded = skip && !skip->as_bool();
            if (downloaded) write_text(mmrl::path_from_utf8(temp), "VIDEO");
            std::string filepath =
                mmrl::move_files_after_download(temp, final_dir, files.files_to_move, downloaded, o.overwrites, log);
            info.set("filepath", Value::string(filepath));
        } catch (const mmrl::Error &e) {
            error = Value::string(e.what());
        }
        const Value *want_error = c.find("error");
        expect("error", name, want_error ? *want_error : Value(), error);
        expect("logs", name, substitute(*c.find("logs"), dir), logs);

        /* The files on disk afterwards. */
        Value got_files = Value::object();
        std::vector<std::string> rels;
        for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator(); ++it) {
            if (it->is_regular_file()) rels.push_back(portable(mmrl::path_to_utf8(it->path().lexically_relative(root))));
        }
        std::sort(rels.begin(), rels.end());
        for (const std::string &rel : rels) {
            std::string data = read_file(root / mmrl::path_from_utf8(rel));
            Value parsed;
            if (rel.size() > 10 && rel.compare(rel.size() - 10, 10, ".info.json") == 0 && data != "{}" &&
                mmrl::read_json(data, parsed) && parsed.type() == Value::Type::Object) {
                parsed.erase("epoch");
                parsed.erase("_version");
                got_files.set(rel, portable_value(parsed));
                continue;
            }
#ifdef _WIN32
            if (rel.size() > 12 && rel.compare(rel.size() - 12, 12, ".description") == 0) data = replace_all(data, "\r\n", "\n");
            data = portable(replace_all(data, "\\\\", "\\"));
#endif
            got_files.set(rel, Value::string(data));
        }
        Value want_files = substitute(*c.find("files"), dir);
#ifdef _WIN32
        want_files = portable_value(want_files);
#endif
        expect("files", name, want_files, got_files);

        /* The info afterwards. */
        const Value &after = *c.find("after");
        for (const auto &m : after.members()) {
            const Value *got = info.find(m.first);
            expect("info " + m.first, name, substitute(m.second, dir), got ? portable_value(*got) : Value());
        }
        fs::remove_all(root, ec);
    }
}

void run_time_cases(const Value &cases) {
    for (const Value &c : cases.items()) {
        const std::string text = c.find("text")->as_string();
        std::optional<long long> got = mmrl::parse_rfc2822_time(text);
        const Value &want = *c.find("time");
        Value got_value = got ? Value::integer(*got) : Value();
        expect("time", text, want, got_value);
    }
}

}  // namespace

int main() {
    std::ifstream in(MMRL_TEST_FIXTURES "/extras_vectors.json", std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Value root;
    if (!mmrl::read_json(text, root)) {
        std::fprintf(stderr, "cannot read extras_vectors.json\n");
        return 1;
    }
    run_subtitle_cases(*root.find("subtitles"));
    run_write_cases(*root.find("writes"));
    run_time_cases(*root.find("times"));
    std::printf("%d checks, %d failures\n", checked, failures);
    return failures ? 1 : 0;
}
