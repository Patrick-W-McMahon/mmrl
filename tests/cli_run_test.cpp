/*
 * Checks the mmrl command's run loop against yt-dlp's own runs
 * (tests/tools/gen_cli_run_vectors.py). Both read the same small site: a
 * Lua adapter here (tests/fixtures/cli_site) and a matching yt-dlp plugin
 * there, with media files whose bytes both sides make the same way. Each
 * case compares the exit status, standard output, standard error, and the
 * files left in the directory.
 */
#include "cli.hpp"
#include "run.hpp"
#include "outtmpl.hpp"
#include "value.hpp"

#include <chrono>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using mmrl::Value;
namespace cli = mmrl::cli;
namespace fs = std::filesystem;

namespace {

const char *const BASE = "http://localhost:18765";

/* A media file's bytes, made as the generator makes them. */
std::string media(const std::string &name) {
    unsigned s = 0;
    for (unsigned char c : name) s += c;
    std::size_t size = 2000 + (s * 37u) % 6000;
    if (name.rfind("big", 0) == 0) size += 30000; /* Larger than --test's 10241 bytes. */
    std::string out(size, '\0');
    for (std::size_t i = 0; i < size; ++i) out[i] = static_cast<char>((i * 7 + s) & 255);
    return out;
}

const char *request_header(const mmrl_fetch_sink *sink, const char *name) {
    std::size_t n = mmrl_fetch_sink_request_header_count(sink);
    for (std::size_t i = 0; i < n; ++i) {
        const char *h = mmrl_fetch_sink_request_header_name(sink, i);
        std::string a(h), b(name);
        std::transform(a.begin(), a.end(), a.begin(), ::tolower);
        std::transform(b.begin(), b.end(), b.begin(), ::tolower);
        if (a == b) return mmrl_fetch_sink_request_header_value(sink, i);
    }
    return nullptr;
}

/* Requests seen per /flaky/ path, for the case running now. With -N, fragments are fetched from several threads. */
std::map<std::string, int> flaky_requests;
std::mutex flaky_mutex;

/* The generator's web server. */
mmrl_status fetch(void *, const char *url, mmrl_fetch_sink *sink) {
    std::string u(url);
    std::string name = u.substr(u.rfind('/') + 1);
    if (std::strcmp(mmrl_fetch_sink_method(sink), "POST") == 0) {
        /* As the generator's server: /login answers each form ("code" asks for the two-factor code). */
        std::size_t size = 0;
        const char *data = static_cast<const char *>(mmrl_fetch_sink_request_body(sink, &size));
        const std::string form(data ? data : "", size);
        std::string body;
        const bool login = u == std::string(BASE) + "/login" || u == "http://127.0.0.1:18765/login";
        if (login) {
            body = form == "username=alice&password=s3cret" || form == "username=tfa&password=s3cret&code=123456" ? "ok"
                   : form == "username=tfa&password=s3cret"                                                       ? "code"
                                                                                                                  : "bad";
        }
        mmrl_fetch_sink_set_status(sink, login ? 200 : 404);
        if (body == "ok") {
            /* A session cookie named for the user. */
            const std::string user = form.substr(9, form.find('&') - 9);
            mmrl_fetch_sink_add_header(sink, "Set-Cookie", ("session=" + user + "-token; Path=/").c_str());
        }
        mmrl_fetch_sink_add_header(sink, "Content-Type", "text/plain");
        mmrl_fetch_sink_add_header(sink, "Content-Length", std::to_string(body.size()).c_str());
        return mmrl_fetch_sink_write(sink, body.data(), body.size());
    }
    if (u == std::string(BASE) + "/hls/play.m3u8" || u == std::string(BASE) + "/hls/n.m3u8" || u == std::string(BASE) + "/hls/slow.m3u8" ||
        u == std::string(BASE) + "/hls/disc.m3u8") {
        /* As the generator's server: play.m3u8's first segment fails twice and its last always; n.m3u8's second fails once. */
        static const std::string play = "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:10\n#EXT-X-MEDIA-SEQUENCE:0\n#EXTINF:10.0,\n/flaky/2/seg1.ts\n#EXTINF:10.0,\n/media/seg2.ts\n#EXTINF:10.0,\n/flaky/99/seg3.ts\n#EXT-X-ENDLIST\n";
        static const std::string n = "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:10\n#EXT-X-MEDIA-SEQUENCE:0\n#EXTINF:10.0,\n/media/n1.ts\n#EXTINF:10.0,\n/flaky/1/n2.ts\n#EXTINF:10.0,\n/media/n3.ts\n#EXTINF:10.0,\n/media/n4.ts\n#EXTINF:10.0,\n/media/n5.ts\n#EXT-X-ENDLIST\n";
        /* slow.m3u8's second segment trickles the first time. */
        static const std::string slow = "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:10\n#EXT-X-MEDIA-SEQUENCE:0\n#EXTINF:10.0,\n/media/s1.ts\n#EXTINF:10.0,\n/slow/bigs2.ts\n#EXT-X-ENDLIST\n";
        /* disc.m3u8 has a discontinuity after its first segment. */
        static const std::string disc = "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:10\n#EXT-X-MEDIA-SEQUENCE:0\n#EXTINF:10.0,\n/media/d1.ts\n#EXT-X-DISCONTINUITY\n#EXTINF:10.0,\n/media/d2.ts\n#EXTINF:10.0,\n/media/d3.ts\n#EXT-X-ENDLIST\n";
        const std::string &playlist = u == std::string(BASE) + "/hls/play.m3u8" ? play
                                      : u == std::string(BASE) + "/hls/n.m3u8"  ? n
                                      : u == std::string(BASE) + "/hls/disc.m3u8" ? disc
                                                                                : slow;
        mmrl_fetch_sink_set_status(sink, 200);
        mmrl_fetch_sink_add_header(sink, "Content-Type", "application/vnd.apple.mpegurl");
        mmrl_fetch_sink_add_header(sink, "Content-Length", std::to_string(playlist.size()).c_str());
        if (std::strcmp(mmrl_fetch_sink_method(sink), "HEAD") != 0) return mmrl_fetch_sink_write(sink, playlist.data(), playlist.size());
        return MMRL_OK;
    }
    if (u == std::string(BASE) + "/need") {
        /* As the generator's server: some of the request's headers. */
        auto h = [&](const char *n) { const char *v = request_header(sink, n); return std::string(v ? v : "-"); };
        const std::string ua = h("User-Agent");
        const std::string body = h("X-Need") + "|" + h("Referer") + "|" + h("Accept-Language") + "|" +
                                 (ua.rfind("Mozilla/5.0 ", 0) == 0 ? "browser" : ua);
        mmrl_fetch_sink_set_status(sink, 200);
        mmrl_fetch_sink_add_header(sink, "Content-Type", "text/plain");
        mmrl_fetch_sink_add_header(sink, "Content-Length", std::to_string(body.size()).c_str());
        if (std::strcmp(mmrl_fetch_sink_method(sink), "HEAD") != 0) return mmrl_fetch_sink_write(sink, body.data(), body.size());
        return MMRL_OK;
    }
    if (u.rfind(std::string(BASE) + "/hdrmedia/", 0) == 0) {
        /* As the generator's server: served only with the format's header. */
        const char *want = name == "hd.mp4" ? "X-Format" : "X-Video";
        const char *got = request_header(sink, want);
        if (!got || std::string(got) != (name == "hd.mp4" ? "f1" : "v1")) {
            mmrl_fetch_sink_set_status(sink, 403);
            mmrl_fetch_sink_add_header(sink, "Content-Length", "0");
            return MMRL_OK;
        }
    }
    static const std::string count = std::string(BASE) + "/count/";
    if (u.compare(0, count.size(), count) == 0) {
        /* How many times this URL was asked for in the case running now, for --wait-for-video. */
        std::string n;
        {
            std::lock_guard<std::mutex> lock(flaky_mutex);
            n = std::to_string(++flaky_requests[u]);
        }
        mmrl_fetch_sink_set_status(sink, 200);
        mmrl_fetch_sink_add_header(sink, "Content-Type", "text/plain");
        mmrl_fetch_sink_add_header(sink, "Content-Length", std::to_string(n.size()).c_str());
        if (std::strcmp(mmrl_fetch_sink_method(sink), "HEAD") != 0) return mmrl_fetch_sink_write(sink, n.data(), n.size());
        return MMRL_OK;
    }
    static const std::regex flaky_re("^http://[^/]+/flaky/(\\d+)/");
    std::smatch fm;
    bool fail = false;
    if (std::regex_search(u, fm, flaky_re)) {
        std::lock_guard<std::mutex> lock(flaky_mutex);
        fail = ++flaky_requests[u] <= std::stoi(fm[1].str());
    }
    if (fail) {
        mmrl_fetch_sink_set_status(sink, 503);
        mmrl_fetch_sink_add_header(sink, "Content-Length", "0");
        return MMRL_OK;
    }
    static const std::string slow = std::string(BASE) + "/slow/";
    if (u.compare(0, slow.size(), slow) == 0 && std::strcmp(mmrl_fetch_sink_method(sink), "HEAD") != 0) {
        bool first;
        {
            std::lock_guard<std::mutex> lock(flaky_mutex);
            first = ++flaky_requests[u] == 1;
        }
        if (first) {
            /* As the generator's server: the first request trickles 1 KiB every quarter second, until the client gives up. */
            std::string body = media(name);
            mmrl_fetch_sink_set_status(sink, 200);
            mmrl_fetch_sink_add_header(sink, "Content-Type", "video/mp4");
            mmrl_fetch_sink_add_header(sink, "Content-Length", std::to_string(body.size()).c_str());
            mmrl_fetch_sink_add_header(sink, "Last-Modified", "Wed, 15 Mar 2023 10:00:00 GMT");
            for (std::size_t i = 0; i < body.size(); i += 1024) {
                mmrl_status st = mmrl_fetch_sink_write(sink, body.data() + i, std::min<std::size_t>(1024, body.size() - i));
                if (st != MMRL_OK) return st;
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
            }
            return MMRL_OK;
        }
    }
    bool served = false;
    for (const char *dir : {"/media/", "/subs/", "/img/", "/flaky/", "/slow/", "/hdrmedia/"}) {
        for (const char *host : {BASE, "http://127.0.0.1:18765"}) {
            const std::string prefix = std::string(host) + dir;
            if (u.compare(0, prefix.size(), prefix) == 0) served = true;
        }
    }
    if (!served || name == "none.mp4") {
        mmrl_fetch_sink_set_status(sink, 404);
        mmrl_fetch_sink_add_header(sink, "Content-Length", "0");
        return MMRL_OK;
    }
    std::string body = media(name);
    std::size_t start = 0, end = body.size() - 1;
    const char *range = request_header(sink, "Range");
    std::cmatch m;
    static const std::regex range_re("bytes=(\\d+)-(\\d*)");
    if (range && std::regex_search(range, m, range_re)) {
        start = std::stoul(m[1].str());
        if (m[2].length()) end = std::min(end, static_cast<std::size_t>(std::stoul(m[2].str())));
        mmrl_fetch_sink_set_status(sink, 206);
        std::string cr = "bytes " + std::to_string(start) + "-" + std::to_string(end) + "/" + std::to_string(body.size());
        mmrl_fetch_sink_add_header(sink, "Content-Range", cr.c_str());
    } else {
        mmrl_fetch_sink_set_status(sink, 200);
    }
    std::string type = name.size() > 5 && name.substr(name.size() - 5) == ".webm" ? "video/webm" : "video/mp4";
    mmrl_fetch_sink_add_header(sink, "Content-Type", type.c_str());
    mmrl_fetch_sink_add_header(sink, "Content-Length", std::to_string(end - start + 1).c_str());
    mmrl_fetch_sink_add_header(sink, "Last-Modified", "Wed, 15 Mar 2023 10:00:00 GMT"); /* As the generator's server. */
    if (std::strcmp(mmrl_fetch_sink_method(sink), "HEAD") != 0)
        return mmrl_fetch_sink_write(sink, body.data() + start, end - start + 1);
    return MMRL_OK;
}

std::string replace_all(std::string s, const std::string &from, const std::string &to) {
    if (from.empty()) return s;
    for (std::size_t p = 0; (p = s.find(from, p)) != std::string::npos; p += to.size()) s.replace(p, from.size(), to);
    return s;
}

/*
 * The --exec vectors run "echo ..." and "exit N" through /bin/sh. The test
 * stands in for the shell with those two, so that it runs the same everywhere.
 */
int fake_shell(const std::string &cmd, std::string &out) {
    std::vector<std::string> words;
    std::string word;
    bool have = false;
    for (std::size_t i = 0; i < cmd.size(); ++i) {
        char c = cmd[i];
        if (c == '\'') {
            std::size_t end = cmd.find('\'', i + 1);
            if (end == std::string::npos) end = cmd.size();
            word += cmd.substr(i + 1, end - i - 1);
            have = true;
            i = end;
        } else if (c == '"') {
            for (++i; i < cmd.size() && cmd[i] != '"'; ++i) {
                if (cmd[i] == '\\' && i + 1 < cmd.size() && std::strchr("\"\\$`", cmd[i + 1])) ++i;
                word += cmd[i];
            }
            have = true;
        } else if (c == '\\' && i + 1 < cmd.size()) {
            word += cmd[++i];
            have = true;
        } else if (c == ' ' || c == '\t') {
            if (have) words.push_back(word);
            word.clear();
            have = false;
        } else {
            word += c;
            have = true;
        }
    }
    if (have) words.push_back(word);
    if (words.empty()) return 0;
    if (words[0] == "exit") return words.size() > 1 ? std::atoi(words[1].c_str()) : 0;
    if (words[0] == "echo") {
        for (std::size_t i = 1; i < words.size(); ++i) out += (i > 1 ? " " : "") + words[i];
        out += "\n";
        return 0;
    }
    return 127;
}

/* json.dumps(sort_keys=True) sorts by code point, as UTF-8 bytes do. */
/* Every User-Agent in http_headers, as the output's lines have it. */
void same_agent(Value &v) {
    if (v.is_object()) {
        if (Value *h = v.find("http_headers"); h && h->is_object() && h->find("User-Agent")) h->set("User-Agent", Value::string("UA"));
        for (auto &m : v.members()) same_agent(m.second);
    } else if (v.is_array()) {
        for (Value &x : v.items()) same_agent(x);
    }
}

Value sorted_keys(const Value &v) {
    if (v.is_array()) {
        Value out = Value::array();
        for (const Value &item : v.items()) out.push(sorted_keys(item));
        return out;
    }
    if (!v.is_object()) return v;
    std::vector<std::pair<std::string, const Value *>> members;
    for (const auto &[k, item] : v.members()) members.emplace_back(k, &item);
    std::sort(members.begin(), members.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    Value out = Value::object();
    for (const auto &[k, item] : members) out.set(k, sorted_keys(*item));
    return out;
}

/* The generator's normalize(). */
#ifdef _WIN32
/* The vectors come from Linux: paths are compared with forward slashes. */
std::string slashes(const std::string &text) { return replace_all(replace_all(text, "\\\\", "/"), "\\", "/"); }

/* A JSON line keeps its escapes, and its strings are given forward slashes once it is read (see canonical). */
bool is_json_object(const std::string &line) {
    Value v;
    return !line.empty() && line[0] == '{' && mmrl::read_json(line, v);
}
#endif

std::vector<std::string> normalize(std::string text, const std::vector<std::string> &dirs) {
    for (const auto &d : dirs) text = replace_all(text, d, "{DIR}");
    static const std::regex progress(R"(^\[download\] +(\d+\.\d+%|  N/A%|[\d.]+[KMGTPEZY]?i?B at|N/A at) )");
    static const std::regex elapsed("( in )(\x1b\\[[0-9;]+m)?\\d\\d:\\d\\d:\\d\\d(\x1b\\[0m)?( at .*)?$");
    static const std::regex colors("\x1b\\[[^m]+m");
    /* Progress lines that redraw in place clear the line first (ESC[K). */
    text = replace_all(text, "\x1b[K", "");
    static const std::regex epoch(R"("epoch": \d+)");
    static const std::regex version(R"("_version": \{[^{}]*\})");
    static const std::regex agent(R"("User-Agent": "[^"]*")");
    static const std::regex sleeping(R"(\[download\] Sleeping \d+\.\d+ seconds)");
    /* A message printed while a progress line is open lands on that line, after the spaces that pad a progress
       line shorter than the one before it: give it its own. Without this, a padded progress line swallowed the
       message whenever the download was slow enough for the progress text to shrink. */
    static const std::regex joined(R"((\S) *\[download\] )");
    text = std::regex_replace(text, joined, "$1\n[download] ");
    std::vector<std::string> out;
    std::size_t pos = 0;
    while (true) {
        std::size_t nl = text.find('\n', pos);
        std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        if (line.find('\r') != std::string::npos) {
            std::vector<std::string> parts;
            std::size_t q = 0;
            while (true) {
                std::size_t r = line.find('\r', q);
                std::string part = line.substr(q, r == std::string::npos ? std::string::npos : r - q);
                if (part.find_first_not_of(" \t\f\v") != std::string::npos) parts.push_back(part);
                if (r == std::string::npos) break;
                q = r + 1;
            }
            line = parts.empty() ? "" : parts.back();
        }
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.pop_back();
        /* (Colored progress lines are matched without their colors.) */
        if (!std::regex_search(std::regex_replace(line, colors, ""), progress)) {
            line = std::regex_replace(line, elapsed, " in $2T$3");
            line = std::regex_replace(line, epoch, "\"epoch\": 0");
            line = std::regex_replace(line, version, "\"_version\": {}");
            line = std::regex_replace(line, agent, "\"User-Agent\": \"UA\"");
            line = std::regex_replace(line, sleeping, "[download] Sleeping N seconds");
#ifdef _WIN32
            if (!is_json_object(line)) line = slashes(line);
#endif
            out.push_back(line);
        }
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    while (!out.empty() && out.back().empty()) out.pop_back();
    return out;
}

std::string read_all(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::string json(const Value &v) {
    std::string s;
    mmrl::write_json(v, s);
    return s;
}

std::string show_lines(const std::vector<std::string> &lines) {
    std::string s;
    for (const auto &l : lines) s += "    " + l + "\n";
    return s;
}

int failures = 0;

void fail(const std::string &args, const std::string &what) {
    ++failures;
    std::cerr << "FAIL [" << args << "]\n" << what << "\n";
}

/*
 * A JSON line in a form both sides can be compared in: keys sorted, numbers
 * compared by value (an adapter's 127 and an extractor's 127.0 are the
 * same), and without what mmrl leaves out on purpose: yt-dlp's private
 * "__" fields (see the 7b notes in docs/roadmap.md).
 */
void canonical(const Value &v, std::string &out) {
    switch (v.type()) {
    case Value::Type::Object: {
        std::vector<std::pair<std::string, const Value *>> members;
        for (const auto &m : v.members()) {
            if (m.first.compare(0, 2, "__") == 0) continue;
            members.emplace_back(m.first, &m.second);
        }
        std::sort(members.begin(), members.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
        out += '{';
        for (const auto &m : members) {
            out += json(Value::string(m.first)) + ':';
            canonical(*m.second, out);
            out += ',';
        }
        out += '}';
        break;
    }
    case Value::Type::Array:
        out += '[';
        for (const auto &item : v.items()) {
            canonical(item, out);
            out += ',';
        }
        out += ']';
        break;
    case Value::Type::Int:
    case Value::Type::Double: {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%.12g", v.as_double());
        out += buf;
        break;
    }
#ifdef _WIN32
    case Value::Type::String: out += json(Value::string(slashes(v.as_string()))); break;
#endif
    default: out += json(v);
    }
}

std::string comparable(const std::string &line) {
    if (line.empty() || line[0] != '{') return line;
    Value v;
    if (!mmrl::read_json(line, v)) return line;
    std::string out;
    canonical(v, out);
    return out;
}

void compare_lines(const std::string &args, const char *stream, const Value &want_v,
                   const std::vector<std::string> &got) {
    std::vector<std::string> want;
    for (const auto &l : want_v.items()) {
#ifdef _WIN32
        /* As normalize() treats the output: forward slashes, outside JSON lines' escapes. */
        want.push_back(is_json_object(l.as_string()) ? l.as_string() : slashes(l.as_string()));
#else
        want.push_back(l.as_string());
#endif
    }
    bool same = want.size() == got.size();
    for (std::size_t i = 0; same && i < want.size(); ++i) same = comparable(want[i]) == comparable(got[i]);
    if (!same) fail(args, std::string(stream) + "\n  want:\n" + show_lines(want) + "  got:\n" + show_lines(got));
}

}  // namespace

int main() {
    const std::string fixtures = MMRL_TEST_FIXTURES;
    Value doc;
    {
        std::string text = read_all(fs::u8path(fixtures + "/cli_run_vectors.json"));
        if (!mmrl::read_json(text, doc)) {
            std::cerr << "cannot read cli_run_vectors.json\n";
            return 1;
        }
    }
    const fs::path start_dir = fs::current_path();
    const fs::path work = fs::temp_directory_path() / ("mmrl-cli-run-" + std::to_string(std::rand()));
    int checked = 0;
    int readonly_skipped = 0;
    int index = 0;
    for (const auto &c : doc.find("cases")->items()) {
        std::vector<std::string> args;
        std::string shown;
        for (const auto &a : c.find("args")->items()) {
            args.push_back(a.as_string());
            shown += (shown.empty() ? "" : " ") + a.as_string();
        }
        fs::path dir = work / std::to_string(index++);
        fs::create_directories(dir);
        flaky_requests.clear();
        bool readonly = false;
        for (const auto &kv : c.find("setup")->members()) {
            if (kv.first == "@readonly") {
                readonly = true;
                continue;
            }
            std::string content = kv.second.as_string();
            const fs::path target = dir / fs::u8path(kv.first);
            fs::create_directories(target.parent_path());
            std::ofstream f(target, std::ios::binary);
            if (content.rfind("@media:", 0) == 0) content = media(content.substr(7));
            if (content.rfind("@file:", 0) == 0) content = read_all(fs::u8path(fixtures + "/" + content.substr(6)));
            f << content;
        }
        if (readonly) {
            /*
             * A folder that can't be written in. Where the system lets this
             * process write there anyway (root, or Windows, which ignores a
             * folder's read-only flag), the case can't happen.
             */
            const auto writable = fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write;
            std::error_code pec;
            fs::permissions(dir, writable, fs::perm_options::remove, pec);
            const fs::path probe = dir / "probe";
            bool can_write = static_cast<bool>(std::ofstream(probe));
            if (can_write || pec) {
                std::error_code ignored;
                fs::remove(probe, ignored);
                fs::permissions(dir, fs::perms::owner_write, fs::perm_options::add, ignored);
                ++readonly_skipped;
                continue;
            }
        }
        fs::current_path(dir);

        std::string out, err;
        int status = 0;
        {
            std::vector<std::string> argv{"--ignore-config"};
            argv.insert(argv.end(), args.begin(), args.end());
            cli::Environment env = cli::Environment::system("mmrl");
            auto parser = cli::make_parser();
            try {
                cli::ParsedOptions r = cli::parse_options(*parser, argv, true, env);
                cli::RunContext ctx;
                ctx.adapter_dir = fixtures + "/cli_site";
                ctx.fetch = fetch;
                ctx.disable_builtin_transport = true;
                ctx.ffmpeg_available = [] { return true; };
                ctx.io.out = [&](const std::string &s) { out += s; };
                ctx.io.err = [&](const std::string &s) { err += s; };
                ctx.io.out_tty = false;
                ctx.io.sleep = [](double) {};
                /* A clock that moves a millisecond each time it is read, and by the time waited. */
                double clock = 1700000000.0;
                ctx.io.clock = [&clock] { return clock += 0.001; };
                ctx.io.wait = [&clock](double seconds) {
                    clock += seconds;
                    return false;
                };
                ctx.io.random = [] { return 0.0; };
                ctx.io.read_line = []() -> std::optional<std::string> { return std::nullopt; };
                ctx.io.now = [] { return 1700000000LL; };
                ctx.io.shell = [&](const std::string &cmd) { return fake_shell(cmd, out); };
                status = cli::run_downloads(r, ctx);
            } catch (const std::exception &e) {
                fs::current_path(start_dir);
                std::error_code ignored;
                if (readonly) fs::permissions(dir, fs::perms::owner_write, fs::perm_options::add, ignored);
                fail(shown, std::string("exception: ") + e.what());
                continue;
            }
        }

        std::vector<std::string> dirs{dir.u8string(), dir.generic_u8string()};
#ifdef _WIN32
        dirs.push_back(replace_all(dir.u8string(), "\\", "\\\\")); /* As JSON writes it. */
#endif
        std::error_code ec;
        fs::path canon = fs::canonical(dir, ec);
        if (!ec && canon != dir) dirs.insert(dirs.begin(), canon.u8string());
        Value files = Value::object();
        Value mtimes = Value::object();
        std::map<std::string, Value> found;
        std::map<std::string, long long> found_mtimes;
        for (const auto &e : fs::recursive_directory_iterator(dir)) {
            if (!e.is_regular_file()) continue;
            std::string rel = fs::relative(e.path(), dir).generic_u8string();
            {
                /* The generator's mtimes: only times before OLD, which --mtime gave. */
                using namespace std::chrono;
                const auto since = fs::last_write_time(e.path()) - fs::file_time_type::clock::now();
                const double unix_time = duration<double>(system_clock::now().time_since_epoch()).count() +
                                         duration<double>(since).count();
                const long long t = static_cast<long long>(unix_time + 0.5);
                if (t < 1700000000) found_mtimes[rel] = t;
            }
            if (rel.size() > 4 && rel.substr(rel.size() - 4) == ".txt") {
                std::string text = read_all(e.path());
                /* A cookie file names the program that wrote it, and Windows writes it with "\r\n", as Python does. */
                if (text.find("# This file is generated by MMRL.") != std::string::npos) {
                    text = replace_all(replace_all(text, "generated by MMRL.", "generated by {PROGRAM}."), "\r\n", "\n");
                }
                found[rel] = Value::string(text);
            } else if (rel.size() > 5 && rel.substr(rel.size() - 5) == ".json") {
                /* The generator's info JSON by content. */
                Value obj;
                std::string text = read_all(e.path());
                if (mmrl::read_json(text, obj)) {
                    if (obj.is_object()) {
                        obj.erase("epoch");
                        obj.erase("_version");
                        /* The User-Agent, as in the generator (yt-dlp's is random per run). */
                        same_agent(obj);
                    }
                    text = mmrl::python_json(sorted_keys(obj));
                    for (const auto &d : dirs) text = replace_all(text, d, "{DIR}");
                }
                found[rel] = Value::string(text);
            } else {
                found[rel] = Value::integer(static_cast<std::int64_t>(fs::file_size(e.path())));
            }
        }
        if (readonly) fs::permissions(dir, fs::perms::owner_write, fs::perm_options::add, ec);
        for (auto &kv : found) files.set(kv.first, kv.second);
        for (auto &kv : found_mtimes) mtimes.set(kv.first, Value::integer(kv.second));
        fs::current_path(start_dir);
        ++checked;

        long long want_exit = c.find("exit")->as_int();
        if (want_exit != status)
            fail(shown, "exit: want " + std::to_string(want_exit) + ", got " + std::to_string(status));
        compare_lines(shown, "stdout", *c.find("stdout"), normalize(out, dirs));
        compare_lines(shown, "stderr", *c.find("stderr"), normalize(err, dirs));
        if (json(*c.find("files")) != json(files))
            fail(shown, "files\n  want: " + json(*c.find("files")) + "\n  got:  " + json(files));
        const Value *want_mtimes = c.find("mtimes");
        const std::string want_m = want_mtimes ? json(*want_mtimes) : json(Value::object());
        if (want_m != json(mtimes)) fail(shown, "mtimes\n  want: " + want_m + "\n  got:  " + json(mtimes));
    }
    std::error_code ec;
    fs::remove_all(work, ec);
    std::printf("cli run: %d cases, %d failures\n", checked, failures);
    if (readonly_skipped) {
        std::printf("cli run: %d cases need a folder this process can't write in, which this system doesn't give\n",
                    readonly_skipped);
    }
    return failures ? 1 : 0;
}
