/*
 * Configuration files and the order they are read in, as yt-dlp reads its
 * own: the command line, then a portable mmrl.conf beside the program, then
 * one in the --paths home directory, then the user's and the system's. Each
 * may name more with --config-locations. The parser sees the arguments of
 * later files first, so the command line wins.
 */
#include "cli.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#else
#include <pwd.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace mmrl::cli {

namespace fs = std::filesystem;

ParsedOptions finish_options(Parser &parser, Value opts, std::vector<std::string> args, const Environment &env);

namespace {

bool is_sep(char c, bool windows) { return c == '/' || (windows && c == '\\'); }

bool is_word(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

std::string expanduser(const std::string &path, const Environment &env) {
    if (path.empty() || path[0] != '~') return path;
    std::size_t i = 1;
    while (i < path.size() && !is_sep(path[i], env.windows)) ++i;
    std::string home;
    if (env.windows) {
        if (auto p = env.getenv("USERPROFILE")) {
            home = *p;
        } else if (auto path_part = env.getenv("HOMEPATH")) {
            home = env.getenv("HOMEDRIVE").value_or("") + *path_part;
        } else {
            return path;
        }
        if (i != 1) {
            /* ~user: a directory beside the current user's. */
            std::string target = path.substr(1, i - 1);
            std::size_t cut = home.find_last_of("/\\");
            home = (cut == std::string::npos ? std::string() : home.substr(0, cut + 1)) + target;
        }
    } else {
        if (i == 1) {
            if (auto h = env.getenv("HOME")) {
                home = *h;
            } else {
#ifndef _WIN32
                const passwd *pw = getpwuid(getuid());
                if (!pw) return path;
                home = pw->pw_dir;
#else
                return path;
#endif
            }
        } else {
#ifndef _WIN32
            std::string name = path.substr(1, i - 1);
            const passwd *pw = getpwnam(name.c_str());
            if (!pw) return path;
            home = pw->pw_dir;
#else
            return path;
#endif
        }
        while (!home.empty() && home.back() == '/') home.pop_back();
        if (home.empty()) home = "/";
        if (home == "/" && i < path.size()) return path.substr(i);
    }
    return home + path.substr(i);
}

/* posixpath.expandvars: $NAME and ${NAME}; unknown names stay as they are. */
std::string expandvars_posix(const std::string &path, const Environment &env) {
    if (path.find('$') == std::string::npos) return path;
    std::string out;
    std::size_t i = 0;
    while (i < path.size()) {
        if (path[i] != '$') {
            out += path[i++];
            continue;
        }
        std::size_t j = i + 1;
        std::string name, whole;
        if (j < path.size() && path[j] == '{') {
            std::size_t close = path.find('}', j + 1);
            if (close == std::string::npos) {
                out += path[i++];
                continue;
            }
            name = path.substr(j + 1, close - j - 1);
            whole = path.substr(i, close + 1 - i);
        } else {
            while (j < path.size() && is_word(path[j])) ++j;
            if (j == i + 1) {
                out += path[i++];
                continue;
            }
            name = path.substr(i + 1, j - i - 1);
            whole = path.substr(i, j - i);
        }
        auto value = env.getenv(name);
        out += value ? *value : whole;
        i += whole.size();
    }
    return out;
}

/* ntpath.expandvars: %NAME%, $NAME, ${NAME}, with '' quoting and %% and $$. */
std::string expandvars_windows(const std::string &path, const Environment &env) {
    if (path.find('$') == std::string::npos && path.find('%') == std::string::npos) return path;
    auto lookup = [&](const std::string &name) -> std::optional<std::string> {
        return env.getenv(name);
    };
    std::string res;
    std::size_t index = 0;
    const std::size_t n = path.size();
    while (index < n) {
        char c = path[index];
        if (c == '\'') {
            std::size_t close = path.find('\'', index + 1);
            if (close == std::string::npos) {
                res += path.substr(index);
                index = n;
            } else {
                res += path.substr(index, close + 1 - index);
                index = close;
            }
        } else if (c == '%') {
            if (index + 1 < n && path[index + 1] == '%') {
                res += c;
                ++index;
            } else {
                std::size_t close = path.find('%', index + 1);
                if (close == std::string::npos) {
                    res += path.substr(index);
                    index = n;
                } else {
                    std::string name = path.substr(index + 1, close - index - 1);
                    auto v = lookup(name);
                    res += v ? *v : "%" + name + "%";
                    index = close;
                }
            }
        } else if (c == '$') {
            if (index + 1 < n && path[index + 1] == '$') {
                res += c;
                ++index;
            } else if (index + 1 < n && path[index + 1] == '{') {
                std::size_t close = path.find('}', index + 2);
                if (close == std::string::npos) {
                    res += path.substr(index);
                    index = n;
                } else {
                    std::string name = path.substr(index + 2, close - index - 2);
                    auto v = lookup(name);
                    res += v ? *v : "${" + name + "}";
                    index = close;
                }
            } else {
                std::size_t j = index + 1;
                std::string name;
                while (j < n && (is_word(path[j]) || path[j] == '-')) name += path[j++];
                auto v = lookup(name);
                res += v ? *v : "$" + name;
                if (j < n) --j;
                index = j;
                if (j >= n) break;
            }
        } else {
            res += c;
        }
        ++index;
    }
    return res;
}

/* Config files may start with a byte order mark, or name a single-byte encoding on a "# coding:" line. */
std::string decode_config(const std::string &data) {
    auto starts = [&](const char *bom, std::size_t len) { return data.size() >= len && data.compare(0, len, bom, len) == 0; };
    auto utf16 = [&](std::size_t skip, bool big) {
        std::string out;
        std::u32string units;
        for (std::size_t i = skip; i + 1 < data.size();) {
            auto unit = [&](std::size_t at) {
                unsigned a = static_cast<unsigned char>(data[at]), b = static_cast<unsigned char>(data[at + 1]);
                return big ? (a << 8 | b) : (b << 8 | a);
            };
            char32_t cp = unit(i);
            i += 2;
            if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < data.size()) {
                char32_t lo = unit(i);
                if (lo >= 0xDC00 && lo < 0xE000) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    i += 2;
                }
            }
            units += cp;
        }
        for (char32_t cp : units) {
            if (cp < 0x80) {
                out += static_cast<char>(cp);
            } else if (cp < 0x800) {
                out += static_cast<char>(0xC0 | (cp >> 6));
                out += static_cast<char>(0x80 | (cp & 0x3F));
            } else if (cp < 0x10000) {
                out += static_cast<char>(0xE0 | (cp >> 12));
                out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (cp & 0x3F));
            } else {
                out += static_cast<char>(0xF0 | (cp >> 18));
                out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
                out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (cp & 0x3F));
            }
        }
        return out;
    };
    auto utf32 = [&](std::size_t skip, bool big) {
        std::string as16;
        for (std::size_t i = skip; i + 3 < data.size(); i += 4) {
            unsigned b0 = static_cast<unsigned char>(data[i]), b1 = static_cast<unsigned char>(data[i + 1]),
                     b2 = static_cast<unsigned char>(data[i + 2]), b3 = static_cast<unsigned char>(data[i + 3]);
            char32_t cp = big ? (b0 << 24 | b1 << 16 | b2 << 8 | b3) : (b3 << 24 | b2 << 16 | b1 << 8 | b0);
            if (cp >= 0x10000) {
                char32_t v = cp - 0x10000;
                char32_t hi = 0xD800 + (v >> 10), lo = 0xDC00 + (v & 0x3FF);
                as16 += static_cast<char>(hi >> 8), as16 += static_cast<char>(hi & 0xFF);
                as16 += static_cast<char>(lo >> 8), as16 += static_cast<char>(lo & 0xFF);
            } else {
                as16 += static_cast<char>(cp >> 8), as16 += static_cast<char>(cp & 0xFF);
            }
        }
        std::string saved = as16;
        return saved;
    };
    if (starts("\xEF\xBB\xBF", 3)) return data.substr(3);
    if (starts("\x00\x00\xFE\xFF", 4)) {
        std::string be16 = utf32(4, true);
        return decode_config(std::string("\xFE\xFF", 2) + be16);
    }
    if (starts("\xFF\xFE\x00\x00", 4)) {
        std::string be16 = utf32(4, false);
        return decode_config(std::string("\xFE\xFF", 2) + be16);
    }
    if (starts("\xFE\xFF", 2)) return utf16(2, true);
    if (starts("\xFF\xFE", 2)) return utf16(2, false);
    /* A "# coding: NAME" first line naming Latin-1. */
    std::string head = data.substr(0, 512);
    head.erase(std::remove(head.begin(), head.end(), '\0'), head.end());
    std::size_t nl = head.find('\n');
    std::string first = head.substr(0, nl);
    if (first.size() > 1 && first[0] == '#') {
        std::size_t k = first.find("coding");
        if (k != std::string::npos) {
            std::size_t colon = first.find(':', k);
            if (colon != std::string::npos) {
                std::string name;
                for (std::size_t i = colon + 1; i < first.size(); ++i) {
                    char ch = first[i];
                    if (ch == ' ' || ch == '\t' || ch == '\r') {
                        if (!name.empty()) break;
                        continue;
                    }
                    name += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                }
                if (name == "latin-1" || name == "latin1" || name == "iso-8859-1" || name == "iso8859-1" || name == "l1") {
                    std::string out;
                    for (char ch : data) {
                        unsigned char u = static_cast<unsigned char>(ch);
                        if (u < 0x80) {
                            out += ch;
                        } else {
                            out += static_cast<char>(0xC0 | (u >> 6));
                            out += static_cast<char>(0x80 | (u & 0x3F));
                        }
                    }
                    return out;
                }
            }
        }
    }
    return data;
}

std::string dirname(const std::string &path, bool windows) {
    std::size_t i = path.size();
    while (i > 0 && !is_sep(path[i - 1], windows)) --i;
    std::string head = path.substr(0, i);
    std::size_t keep = head.size();
    while (keep > 1 && is_sep(head[keep - 1], windows)) --keep;
    if (keep < head.size() && keep > 0 && !(keep == 1 && is_sep(head[0], windows))) head.resize(keep);
    else if (keep == 1 && is_sep(head[0], windows)) head.resize(1);
    return head;
}

std::vector<std::string> hide_login_info(std::vector<std::string> opts) {
    static const std::set<std::string> priv = {"-p", "--password", "-u", "--username", "--video-password",
                                               "--ap-password", "--ap-username"};
    for (auto &o : opts) {
        std::size_t eq = o.find('=');
        if (eq != std::string::npos && eq + 1 < o.size() && priv.count(o.substr(0, eq))) o = o.substr(0, eq) + "=PRIVATE";
    }
    for (std::size_t i = 0; i + 1 < opts.size(); ++i) {
        if (priv.count(opts[i])) opts[i + 1] = "PRIVATE";
    }
    return opts;
}

struct Config {
    Parser *parser;
    std::string label;
    std::shared_ptr<std::set<std::string>> loaded;
    const Environment *env;
    std::vector<std::unique_ptr<Config>> configs;
    std::optional<std::vector<std::string>> own_args, parsed_args;
    std::string filename;

    Config(Parser *p, std::string l, std::shared_ptr<std::set<std::string>> paths, const Environment *e)
        : parser(p), label(std::move(l)), loaded(std::move(paths)), env(e) {}

    [[noreturn]] void error(const std::string &msg) const { throw UsageError{parser->usage_error(msg)}; }

    bool init(std::vector<std::string> args, std::string file) {
        own_args = std::move(args);
        filename = std::move(file);
        return load_configs();
    }

    bool load_configs() {
        std::string directory;
        if (!filename.empty()) {
            std::string location = env->realpath(filename);
            directory = dirname(location, env->windows);
            if (loaded->count(location)) return false;
            loaded->insert(location);
        }
        ParseResult r = parser->parse_known(own_args.value_or(std::vector<std::string>{}));
        parsed_args = own_args;
        const Value *locations = r.values.find("config_locations");
        if (locations && locations->is_array()) {
            for (const Value &item : locations->items()) {
                std::string location = item.as_string();
                if (location == "-") {
                    if (loaded->count(location)) continue;
                    loaded->insert(location);
                    std::vector<std::string> args;
                    try {
                        args = shlex_split(env->read_stdin("options"), true);
                    } catch (const std::runtime_error &e) {
                        throw std::invalid_argument(e.what());
                    }
                    append_config(std::move(args), "", "stdin");
                    continue;
                }
                location = join_path(directory, expand_path(location, *env), env->windows);
                if (env->is_dir(location)) location = join_path(location, "mmrl.conf", env->windows);
                if (!env->exists(location)) error("config location " + location + " does not exist");
                append_config(read_file(location, *env).value_or(std::vector<std::string>{}), location, "");
            }
        }
        return true;
    }

    void append_config(std::vector<std::string> args, std::string file, std::string config_label) {
        auto c = std::make_unique<Config>(parser, std::move(config_label), loaded, env);
        if (c->init(std::move(args), std::move(file))) configs.push_back(std::move(c));
    }

    void all_args(std::vector<std::string> &out) const {
        for (auto it = configs.rbegin(); it != configs.rend(); ++it) (*it)->all_args(out);
        if (parsed_args) out.insert(out.end(), parsed_args->begin(), parsed_args->end());
    }

    std::vector<std::string> all_args() const {
        std::vector<std::string> out;
        all_args(out);
        return out;
    }

    std::string str() const {
        std::string name;
        for (const std::string &part : {label, std::string("config"), filename.empty() ? std::string() : "\"" + filename + "\""}) {
            if (part.empty()) continue;
            if (!name.empty()) name += ' ';
            name += part;
        }
        std::vector<std::string> parts;
        if (own_args) {
            Value list = Value::array();
            for (const auto &a : hide_login_info(*own_args)) list.push(Value::string(a));
            std::string first = name;
            if (!first.empty()) first[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(first[0])));
            parts.push_back(first + ": " + python_repr_list(list));
        }
        for (const auto &c : configs) {
            std::string text = "\n" + c->str();
            std::string replaced;
            for (char ch : text) {
                replaced += ch;
                if (ch == '\n') replaced += "| ";
            }
            parts.push_back(replaced.substr(1));
        }
        std::string out;
        for (const auto &p : parts) {
            if (p.empty()) continue;
            if (!out.empty()) out += '\n';
            out += p;
        }
        return out;
    }

    static std::string python_repr_list(const Value &list);
    static std::optional<std::vector<std::string>> read_file(const std::string &file, const Environment &env);
};

std::string py_repr_str(const std::string &s) {
    bool has_single = s.find('\'') != std::string::npos, has_double = s.find('"') != std::string::npos;
    char q = (has_single && !has_double) ? '"' : '\'';
    std::string out(1, q);
    for (unsigned char c : s) {
        if (c == static_cast<unsigned char>(q) || c == '\\') {
            out += '\\';
            out += static_cast<char>(c);
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c == '\t') {
            out += "\\t";
        } else if (c < 0x20 || c == 0x7f) {
            static const char *hex = "0123456789abcdef";
            out += "\\x";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            out += static_cast<char>(c);
        }
    }
    out += q;
    return out;
}

std::string Config::python_repr_list(const Value &list) {
    std::string out = "[";
    bool first = true;
    for (const Value &v : list.items()) {
        if (!first) out += ", ";
        first = false;
        out += py_repr_str(v.as_string());
    }
    return out + "]";
}

std::optional<std::vector<std::string>> Config::read_file(const std::string &file, const Environment &env) {
    auto data = env.read_file(file);
    if (!data) return std::nullopt;
    try {
        return shlex_split(decode_config(*data), true);
    } catch (const std::runtime_error &e) {
        throw std::invalid_argument("Unable to parse \"" + file + "\": " + e.what());
    }
}

bool ignoreconfig(const Value &values) {
    const Value *v = values.find("ignoreconfig");
    return v && v->is_bool() && v->as_bool();
}

}  // namespace

std::string join_path(const std::string &a, const std::string &b, bool windows) {
    if (b.empty()) return a.empty() ? b : (is_sep(a.back(), windows) ? a : a + (windows ? "\\" : "/"));
    if (is_sep(b[0], windows)) {
        if (windows && a.size() >= 2 && a[1] == ':') return a.substr(0, 2) + b;
        return b;
    }
    if (windows && b.size() >= 2 && b[1] == ':') return b;
    if (a.empty()) return b;
    if (is_sep(a.back(), windows)) return a + b;
    return a + (windows ? "\\" : "/") + b;
}

std::string expand_path(const std::string &path, const Environment &env) {
    std::string user = expanduser(path, env);
    return env.windows ? expandvars_windows(user, env) : expandvars_posix(user, env);
}

Environment Environment::system(const std::string &argv0) {
    Environment env;
    env.getenv = [](const std::string &name) -> std::optional<std::string> {
#ifdef _WIN32
        std::wstring wname(name.begin(), name.end());
        DWORD n = GetEnvironmentVariableW(wname.c_str(), nullptr, 0);
        if (n == 0) return std::nullopt;
        std::wstring buf(n, L'\0');
        n = GetEnvironmentVariableW(wname.c_str(), buf.data(), n);
        buf.resize(n);
        int len = WideCharToMultiByte(CP_UTF8, 0, buf.data(), static_cast<int>(buf.size()), nullptr, 0, nullptr, nullptr);
        std::string out(static_cast<std::size_t>(len), '\0');
        WideCharToMultiByte(CP_UTF8, 0, buf.data(), static_cast<int>(buf.size()), out.data(), len, nullptr, nullptr);
        return out;
#else
        const char *v = std::getenv(name.c_str());
        if (!v) return std::nullopt;
        return std::string(v);
#endif
    };
    env.read_file = [](const std::string &path) -> std::optional<std::string> {
        std::ifstream in(fs::u8path(path), std::ios::binary);
        if (!in) return std::nullopt;
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    };
    env.is_dir = [](const std::string &path) {
        std::error_code ec;
        return fs::is_directory(fs::u8path(path), ec);
    };
    env.exists = [](const std::string &path) {
        std::error_code ec;
        return fs::exists(fs::u8path(path), ec);
    };
    env.realpath = [](const std::string &path) {
        std::error_code ec;
        fs::path p = fs::weakly_canonical(fs::absolute(fs::u8path(path), ec), ec);
        return p.lexically_normal().u8string();
    };
    env.read_stdin = [](const std::string &what) {
        if (!what.empty()) {
#ifdef _WIN32
            std::cerr << "Reading " << what << " from STDIN - EOF (Ctrl+Z) to end:\n";
#else
            std::cerr << "Reading " << what << " from STDIN - EOF (Ctrl+D) to end:\n";
#endif
        }
        return std::string(std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>());
    };
    env.get_password = [](const std::string &prompt) {
        std::cerr << prompt << std::flush;
        std::string line;
#ifdef _WIN32
        HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
        DWORD mode = 0;
        bool console = GetConsoleMode(h, &mode) != 0;
        if (console) SetConsoleMode(h, mode & ~static_cast<DWORD>(ENABLE_ECHO_INPUT));
        std::getline(std::cin, line);
        if (console) SetConsoleMode(h, mode);
#else
        termios old{};
        bool tty = tcgetattr(STDIN_FILENO, &old) == 0;
        if (tty) {
            termios quiet = old;
            quiet.c_lflag &= ~static_cast<tcflag_t>(ECHO);
            tcsetattr(STDIN_FILENO, TCSANOW, &quiet);
        }
        std::getline(std::cin, line);
        if (tty) tcsetattr(STDIN_FILENO, TCSANOW, &old);
#endif
        std::cerr << "\n";
        if (!line.empty() && line.back() == '\r') line.pop_back();
        return line;
    };
    std::error_code ec;
    fs::path exe = fs::u8path(argv0);
#ifdef __linux__
    fs::path self = fs::read_symlink("/proc/self/exe", ec);
    if (!ec) exe = self;
#elif defined(_WIN32)
    wchar_t buf[32768];
    DWORD n = GetModuleFileNameW(nullptr, buf, 32768);
    if (n > 0 && n < 32768) exe = fs::path(std::wstring(buf, n));
#endif
    env.executable_dir = fs::absolute(exe, ec).parent_path().u8string();
#ifdef _WIN32
    env.windows = true;
#endif
    return env;
}

/* yt-dlp's parseOpts. */
ParsedOptions parse_options(Parser &parser, const std::vector<std::string> &argv, bool ignore_config_files,
                            const Environment &env) {
    auto loaded = std::make_shared<std::set<std::string>>();
    Config root(&parser, "", loaded, &env);
    auto root_known = [&]() { return parser.parse_known(root.all_args()).values; };

    auto read_config = [&](const std::string &dir, const std::string &name) -> std::optional<std::pair<std::vector<std::string>, std::string>> {
        std::string path = join_path(dir, name, env.windows);
        auto conf = Config::read_file(path, env);
        if (conf) return std::make_pair(*conf, path);
        return std::nullopt;
    };
    auto from_dirs = [&](const std::vector<std::string> &dirs) -> std::optional<std::pair<std::vector<std::string>, std::string>> {
        for (const std::string &dir : dirs) {
            std::string head = dirname(dir, env.windows);
            std::size_t cut = dir.find_last_of(env.windows ? "/\\" : "/");
            std::string tail = cut == std::string::npos ? dir : dir.substr(cut + 1);
            if (auto c = read_config(head, "mmrl.conf")) return c;
            if (!tail.empty() && tail[0] == '.') {
                if (auto c = read_config(head, "mmrl.conf.txt")) return c;
            }
            if (auto c = read_config(dir, "config")) return c;
            if (auto c = read_config(dir, "config.txt")) return c;
        }
        return std::nullopt;
    };
    auto user_dirs = [&]() {
        std::vector<std::string> dirs;
        std::string xdg = env.getenv("XDG_CONFIG_HOME").value_or("");
        if (xdg.empty()) xdg = expanduser("~/.config", env);
        dirs.push_back(join_path(xdg, "mmrl", env.windows));
        std::string appdata = env.getenv(env.windows ? "APPDATA" : "appdata").value_or("");
        if (!appdata.empty()) dirs.push_back(join_path(appdata, "mmrl", env.windows));
        dirs.push_back(join_path(expanduser("~", env), ".mmrl", env.windows));
        return dirs;
    };
    /* Adds a config and says whether to go on. */
    auto add_config = [&](const std::string &label, const std::optional<std::string> &path, bool user, bool system) {
        if (ignoreconfig(root_known())) return false;
        std::optional<std::pair<std::vector<std::string>, std::string>> found;
        if (user) {
            found = from_dirs(user_dirs());
        } else if (system) {
            found = from_dirs({"/etc/mmrl"});
        } else {
            std::string current = join_path(*path, "mmrl.conf", env.windows);
            auto args = Config::read_file(current, env);
            if (args) found = std::make_pair(*args, current);
        }
        if (found) root.append_config(found->first, found->second, label);
        return true;
    };

    ParsedOptions out;
    bool verbose = false;
    try {
        try {
            root.append_config(argv, "", ignore_config_files ? "Override" : "Command-line");
            bool loaded_all = !ignore_config_files && add_config("Portable", env.executable_dir, false, false);
            if (loaded_all) {
                const Value known = root_known();
                std::string home;
                if (const Value *paths = known.find("paths")) {
                    if (const Value *h = paths->find("home"); h && h->is_string()) home = h->as_string();
                }
                std::string expanded = expand_path(home, env);
                std::size_t a = expanded.find_first_not_of(" \t\n\r\f\v");
                std::size_t b = expanded.find_last_not_of(" \t\n\r\f\v");
                expanded = a == std::string::npos ? std::string() : expanded.substr(a, b - a + 1);
                loaded_all = add_config("Home", expanded, false, false) && add_config("User", std::nullopt, true, false) &&
                             add_config("System", std::nullopt, false, true);
            }
            if (loaded_all && ignoreconfig(root_known())) {
                for (auto it = root.configs.begin(); it != root.configs.end(); ++it) {
                    if ((*it)->label == "User") {
                        root.configs.erase(it);
                        break;
                    }
                }
            }
        } catch (const std::invalid_argument &e) {
            throw UsageError{parser.usage_error(e.what())};
        }
        try {
            root.configs.at(0)->load_configs();
        } catch (const std::invalid_argument &e) {
            throw UsageError{parser.usage_error(e.what())};
        }
        ParseResult r = parser.parse(root.all_args());
        const Value *v = r.values.find("verbose");
        verbose = v && v->is_bool() && v->as_bool();
        if (verbose) {
            std::string text = "\n" + root.str();
            std::string replaced;
            for (std::size_t i = 0; i < text.size(); ++i) {
                if (text.compare(i, 3, "\n| ") == 0) {
                    replaced += "\n[debug] ";
                    i += 2;
                } else {
                    replaced += text[i];
                }
            }
            out.debug_text = replaced.substr(1) + "\n";
        }
        const Value *help = r.values.find("print_help");
        if (help && help->is_bool() && help->as_bool()) {
            out.print_help = true;
            return out;
        }
        ParsedOptions done = finish_options(parser, std::move(r.values), std::move(r.args), env);
        done.debug_text = out.debug_text;
        return done;
    } catch (const Parser::VersionRequested &) {
        out.print_version = true;
        return out;
    }
}

}  // namespace mmrl::cli
