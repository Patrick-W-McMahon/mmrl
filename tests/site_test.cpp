/*
 * Checks the site adapters in adapters/ against yt-dlp's own extractors
 * (tests/tools/gen_site_vectors.py). Each case gives both programs the same
 * recorded answers from the site, in place of the network, and compares
 * what the mmrl command prints, its exit status and the requests it made.
 *
 * Both sides are compared as JSON values with keys sorted. A field yt-dlp
 * sets to null counts the same as one mmrl leaves out (see the 9a notes in
 * docs/roadmap.md).
 */
#include "cli.hpp"
#include "run.hpp"
#include "value.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <string>
#include <vector>

using mmrl::Value;
namespace cli = mmrl::cli;

namespace {

int failures = 0;

std::string json(const Value &v) {
    std::string s;
    mmrl::write_json(v, s);
    return s;
}

std::string read_all(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::string str_of(const Value *v) { return v && v->is_string() ? v->as_string() : std::string(); }

/* Keys sorted, numbers by value, nulls and yt-dlp's private "__" fields left out. */
void canonical(const Value &v, std::string &out) {
    switch (v.type()) {
    case Value::Type::Object: {
        std::vector<std::pair<std::string, const Value *>> members;
        for (const auto &m : v.members()) {
            if (m.first.compare(0, 2, "__") == 0 || m.second.is_null()) continue;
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
        std::snprintf(buf, sizeof buf, "%.15g", v.as_double());
        out += buf;
        break;
    }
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

/* The generator's normalize(). */
std::vector<std::string> lines_of(const std::string &text) {
    static const std::regex epoch(R"("epoch": \d+)");
    static const std::regex version(R"("_version": \{[^{}]*\})");
    static const std::regex agent(R"("User-Agent": "[^"]*")");
    static const std::regex report(R"(([;,]) please report this issue on .*$)");
    std::vector<std::string> out;
    std::size_t pos = 0;
    while (true) {
        std::size_t nl = text.find('\n', pos);
        std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        while (!line.empty() && (line.back() == ' ' || line.back() == '\r' || line.back() == '\t')) line.pop_back();
        line = std::regex_replace(line, epoch, "\"epoch\": 0");
        line = std::regex_replace(line, version, "\"_version\": {}");
        line = std::regex_replace(line, agent, "\"User-Agent\": \"UA\"");
        line = std::regex_replace(line, report, "$1 please report this issue");
        out.push_back(line);
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    while (!out.empty() && out.back().empty()) out.pop_back();
    return out;
}

void compare_lines(const std::string &name, const char *stream, const Value &want_v, const std::vector<std::string> &got) {
    std::vector<std::string> want;
    for (const auto &l : want_v.items()) want.push_back(l.as_string());
    bool same = want.size() == got.size();
    for (std::size_t i = 0; same && i < want.size(); ++i) same = comparable(want[i]) == comparable(got[i]);
    if (same) return;
    ++failures;
    std::string text = "FAIL [" + name + "] " + stream + "\n  want:\n";
    for (const auto &l : want) text += "    " + l + "\n";
    text += "  got:\n";
    for (const auto &l : got) text += "    " + l + "\n";
    std::cerr << text;
}

struct Replay {
    const Value *responses = nullptr;
    Value requests = Value::array();
    std::vector<bool> used; /* Responses marked "once" that have answered. */
};

mmrl_status replay(void *user, const char *url_c, mmrl_fetch_sink *sink) {
    auto &r = *static_cast<Replay *>(user);
    std::string url = url_c;
    if (std::size_t hash = url.find('#'); hash != std::string::npos) url.resize(hash);
    /* Bandcamp's stat URLs carry a random number: recorded as 0, as the generator records it. */
    static const std::regex rand_param(R"(([?&])\.rand=\d+)");
    url = std::regex_replace(url, rand_param, "$1.rand=0");
    /* Twitch's usher URLs carry a random number too. */
    static const std::regex usher_p(R"(^(https://usher\.ttvnw\.net/[^?#]*\?(?:[^#]*&)?)p=\d+)");
    url = std::regex_replace(url, usher_p, "$1p=0");
    const std::string method = mmrl_fetch_sink_method(sink);
    std::size_t size = 0;
    const void *data = mmrl_fetch_sink_request_body(sink, &size);
    std::string body = data ? std::string(static_cast<const char *>(data), size) : std::string();
    Value entry = Value::object();
    entry.set("method", Value::string(method));
    entry.set("url", Value::string(url));
    if (!body.empty()) entry.set("body", Value::string(body));
    r.requests.push(entry);
    const auto &items = r.responses->items();
    if (r.used.size() < items.size()) r.used.resize(items.size(), false);
    for (std::size_t index = 0; index < items.size(); ++index) {
        const Value &resp = items[index];
        /* A response marked "once" answers one request, so that a later one gets the next response. */
        if (r.used[index]) continue;
        std::string want_method = str_of(resp.find("method"));
        if (want_method.empty()) want_method = "GET";
        if (str_of(resp.find("url")) != url || want_method != method) continue;
        if (const Value *rb = resp.find("request_body"); rb && str_of(rb) != body) continue;
        if (const Value *once = resp.find("once"); once && once->is_bool() && once->as_bool()) r.used[index] = true;
        const Value *status = resp.find("status");
        mmrl_fetch_sink_set_status(sink, status ? static_cast<int>(status->as_int()) : 200);
        if (const Value *final_url = resp.find("final_url")) mmrl_fetch_sink_set_final_url(sink, str_of(final_url).c_str());
        const Value *headers = resp.find("headers");
        bool has_type = false;
        if (headers && headers->is_object()) {
            for (const auto &h : headers->members()) {
                std::string lower = h.first;
                std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
                if (lower == "content-type") has_type = true;
                mmrl_fetch_sink_add_header(sink, h.first.c_str(), str_of(&h.second).c_str());
            }
        }
        std::string text;
        if (const Value *j = resp.find("json")) {
            text = json(*j);
            if (!has_type) mmrl_fetch_sink_add_header(sink, "Content-Type", "application/json");
        } else {
            text = str_of(resp.find("body"));
        }
        mmrl_fetch_sink_write(sink, text.data(), text.size());
        return MMRL_OK;
    }
    mmrl_fetch_sink_set_status(sink, 404);
    mmrl_fetch_sink_add_header(sink, "Content-Type", "text/plain");
    mmrl_fetch_sink_write(sink, "not recorded", 12);
    return MMRL_OK;
}

namespace fs = std::filesystem;

/* A case's "cache": files to put in a fresh cache folder, as gen_site_vectors.py's seed_cache. */
void seed_cache(const fs::path &dir, const Value &cache) {
    for (const auto &m : cache.members()) {
        fs::path path = dir / fs::u8path(m.first);
        fs::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary);
        if (const Value *text = m.second.find("text")) {
            out << text->as_string();
        } else {
            Value file = Value::object();
            file.set("mmrl_version", Value::string("0.0.0"));
            file.set("data", *m.second.find("data"));
            out << json(file);
        }
    }
}

/* What the folder holds afterwards, as read_cache reads it. */
Value read_cache(const fs::path &dir) {
    std::vector<std::pair<std::string, Value>> found;
    for (const auto &e : fs::recursive_directory_iterator(dir)) {
        if (!e.is_regular_file()) continue;
        std::string name = fs::relative(e.path(), dir).generic_u8string();
        std::string text = read_all(e.path().u8string());
        Value data, entry = Value::object();
        const Value *d = nullptr;
        if (mmrl::read_json(text, data) && data.is_object() && data.find("mmrl_version") && (d = data.find("data"))) {
            entry.set("data", *d);
        } else {
            entry.set("text", Value::string(text));
        }
        found.emplace_back(name, entry);
    }
    std::sort(found.begin(), found.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    Value out = Value::object();
    for (auto &f : found) out.set(f.first, f.second);
    return out;
}

/* The cache folder's name as <cache>, with the rest of a path after it written with "/". */
std::string hide_cache_dir(std::string text, const std::string &dir, const std::string &mark = "<cache>") {
    for (std::size_t at = text.find(dir); at != std::string::npos; at = text.find(dir, at)) {
        text.replace(at, dir.size(), mark);
        at += mark.size();
        for (std::size_t i = at; i < text.size() && text[i] != ' ' && text[i] != '\n' && text[i] != '\''; ++i) {
            if (text[i] == '\\') text[i] = '/';
        }
    }
    return text;
}

}  // namespace

int main() {
    /* Local times, like a live video's title, are read in UTC, as the vectors were made. */
#ifdef _WIN32
    _putenv_s("TZ", "UTC");
    _tzset();
#else
    setenv("TZ", "UTC", 1);
    tzset();
#endif
    Value doc;
    if (!mmrl::read_json(read_all(MMRL_TEST_FIXTURES "/site_vectors.json"), doc)) {
        std::cerr << "cannot read site_vectors.json\n";
        return 1;
    }
    std::size_t count = 0;
    for (const Value &c : doc.find("cases")->items()) {
        ++count;
        const std::string name = str_of(c.find("site")) + ": " + str_of(c.find("name"));
        std::vector<std::string> argv{"--ignore-config", "--no-cache-dir"};
        if (const Value *args = c.find("args")) {
            for (const Value &a : args->items()) argv.push_back(a.as_string());
        } else {
            argv.push_back("-j");
        }
        fs::path cache_dir;
        const Value *cache = c.find("cache");
        if (cache) {
            static int n = 0;
            cache_dir = fs::temp_directory_path() / ("mmrl-site-cache-" + std::to_string(++n));
            fs::remove_all(cache_dir);
            fs::create_directories(cache_dir);
            seed_cache(cache_dir, *cache);
            argv.insert(argv.begin() + 2, {"--cache-dir", cache_dir.u8string()});
        }
        fs::path cookie_file;
        if (const Value *cookies = c.find("cookies")) {
            static int k = 0;
            cookie_file = fs::temp_directory_path() / ("mmrl-site-cookies-" + std::to_string(++k) + ".txt");
            std::ofstream(cookie_file, std::ios::binary) << cookies->as_string();
            argv.insert(argv.begin() + 2, {"--cookies", cookie_file.u8string()});
        }
        argv.push_back(str_of(c.find("url")));

        Replay rec;
        rec.responses = c.find("responses");
        std::string out, err;
        int status = 0;
        try {
            cli::Environment env = cli::Environment::system("mmrl");
            auto parser = cli::make_parser();
            cli::ParsedOptions r = cli::parse_options(*parser, argv, true, env);
            cli::RunContext ctx;
            ctx.adapter_dir = MMRL_ADAPTERS;
            ctx.fetch = replay;
            ctx.fetch_user_data = &rec;
            ctx.disable_builtin_transport = true;
            ctx.ffmpeg_available = [] { return true; };
            ctx.io.out = [&](const std::string &s) { out += s; };
            ctx.io.err = [&](const std::string &s) { err += s; };
            ctx.io.out_tty = false;
            ctx.io.sleep = [](double) {};
            ctx.io.now = [] { return 1700000000LL; };
            ctx.io.clock = [] { return 1700000000.0; };
            status = cli::run_downloads(r, ctx);
        } catch (const std::exception &e) {
            ++failures;
            std::cerr << "FAIL [" << name << "] exception: " << e.what() << "\n";
            continue;
        }
        if (status != c.find("exit")->as_int()) {
            ++failures;
            std::cerr << "FAIL [" << name << "] exit " << status << ", want " << c.find("exit")->as_int() << "\n";
        }
        if (cache) {
            out = hide_cache_dir(out, cache_dir.u8string());
            err = hide_cache_dir(err, cache_dir.u8string());
            std::string want_cache, got_cache;
            canonical(*c.find("cache_after"), want_cache);
            canonical(read_cache(cache_dir), got_cache);
            if (want_cache != got_cache) {
                ++failures;
                std::cerr << "FAIL [" << name << "] cache\n  want: " << want_cache << "\n  got:  " << got_cache << "\n";
            }
            std::error_code ec;
            fs::remove_all(cache_dir, ec);
        }
        if (!cookie_file.empty()) {
            out = hide_cache_dir(out, cookie_file.u8string(), "<cookies>");
            err = hide_cache_dir(err, cookie_file.u8string(), "<cookies>");
            std::error_code ec;
            fs::remove(cookie_file, ec);
        }
        compare_lines(name, "stdout", *c.find("stdout"), lines_of(out));
        compare_lines(name, "stderr", *c.find("stderr"), lines_of(err));
        std::string want_requests, got_requests;
        canonical(*c.find("requests"), want_requests);
        canonical(rec.requests, got_requests);
        if (want_requests != got_requests) {
            ++failures;
            std::cerr << "FAIL [" << name << "] requests\n  want: " << json(*c.find("requests")) << "\n  got:  " << json(rec.requests) << "\n";
        }
    }
    if (failures) {
        std::cerr << "site checks: " << count << " cases, " << failures << " failures\n";
        return 1;
    }
    std::cout << "all " << count << " site cases match yt-dlp\n";
    return 0;
}
