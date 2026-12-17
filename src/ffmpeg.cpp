#include "ffmpeg.hpp"

#include "fileutil.hpp"
#include "internal.hpp"
#include "outtmpl.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace mmrl {
namespace pp {

namespace {

#ifdef _WIN32
constexpr char kSep = '\\';
#else
constexpr char kSep = '/';
#endif

bool is_sep(char c) {
#ifdef _WIN32
    return c == '/' || c == '\\';
#else
    return c == '/';
#endif
}

std::string join_path(const std::string &dir, const std::string &name) {
    if (dir.empty()) return name;
    if (is_sep(dir.back())) return dir + name;
    return dir + kSep + name;
}

std::string base_name(const std::string &path) {
    std::size_t i = path.size();
    while (i > 0 && !is_sep(path[i - 1])) --i;
    return path.substr(i);
}

std::string dir_name_of_abs(const std::string &path) {
    std::error_code ec;
    fs::path abs = fs::absolute(path_from_utf8(path), ec);
    std::string a = ec ? path : path_to_utf8(abs);
    std::size_t i = a.size();
    while (i > 0 && !is_sep(a[i - 1])) --i;
    if (i == 0) return "";
    std::string d = a.substr(0, i - 1);
    return d.empty() ? a.substr(0, 1) : d;
}

std::string lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string strip(const std::string &s) {
    std::size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::vector<std::string> split_lines(const std::string &s) {
    /* Python's str.splitlines for the line ends ffmpeg writes. */
    std::vector<std::string> lines;
    std::string cur;
    for (std::size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '\n' || c == '\r') {
            lines.push_back(cur);
            cur.clear();
            if (c == '\r' && i + 1 < s.size() && s[i + 1] == '\n') ++i;
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) lines.push_back(cur);
    return lines;
}

const std::vector<std::pair<const char *, const char *>> kIso639 = {
    {"aa", "aar"}, {"ab", "abk"}, {"ae", "ave"}, {"af", "afr"}, {"ak", "aka"}, {"am", "amh"}, {"an", "arg"},
    {"ar", "ara"}, {"as", "asm"}, {"av", "ava"}, {"ay", "aym"}, {"az", "aze"}, {"ba", "bak"}, {"be", "bel"},
    {"bg", "bul"}, {"bh", "bih"}, {"bi", "bis"}, {"bm", "bam"}, {"bn", "ben"}, {"bo", "bod"}, {"br", "bre"},
    {"bs", "bos"}, {"ca", "cat"}, {"ce", "che"}, {"ch", "cha"}, {"co", "cos"}, {"cr", "cre"}, {"cs", "ces"},
    {"cu", "chu"}, {"cv", "chv"}, {"cy", "cym"}, {"da", "dan"}, {"de", "deu"}, {"dv", "div"}, {"dz", "dzo"},
    {"ee", "ewe"}, {"el", "ell"}, {"en", "eng"}, {"eo", "epo"}, {"es", "spa"}, {"et", "est"}, {"eu", "eus"},
    {"fa", "fas"}, {"ff", "ful"}, {"fi", "fin"}, {"fj", "fij"}, {"fo", "fao"}, {"fr", "fra"}, {"fy", "fry"},
    {"ga", "gle"}, {"gd", "gla"}, {"gl", "glg"}, {"gn", "grn"}, {"gu", "guj"}, {"gv", "glv"}, {"ha", "hau"},
    {"he", "heb"}, {"hi", "hin"}, {"ho", "hmo"}, {"hr", "hrv"}, {"ht", "hat"}, {"hu", "hun"}, {"hy", "hye"},
    {"hz", "her"}, {"ia", "ina"}, {"id", "ind"}, {"ie", "ile"}, {"ig", "ibo"}, {"ii", "iii"}, {"ik", "ipk"},
    {"in", "ind"}, {"io", "ido"}, {"is", "isl"}, {"it", "ita"}, {"iu", "iku"}, {"iw", "heb"}, {"ja", "jpn"},
    {"ji", "yid"}, {"jv", "jav"}, {"ka", "kat"}, {"kg", "kon"}, {"ki", "kik"}, {"kj", "kua"}, {"kk", "kaz"},
    {"kl", "kal"}, {"km", "khm"}, {"kn", "kan"}, {"ko", "kor"}, {"kr", "kau"}, {"ks", "kas"}, {"ku", "kur"},
    {"kv", "kom"}, {"kw", "cor"}, {"ky", "kir"}, {"la", "lat"}, {"lb", "ltz"}, {"lg", "lug"}, {"li", "lim"},
    {"ln", "lin"}, {"lo", "lao"}, {"lt", "lit"}, {"lu", "lub"}, {"lv", "lav"}, {"mg", "mlg"}, {"mh", "mah"},
    {"mi", "mri"}, {"mk", "mkd"}, {"ml", "mal"}, {"mn", "mon"}, {"mr", "mar"}, {"ms", "msa"}, {"mt", "mlt"},
    {"my", "mya"}, {"na", "nau"}, {"nb", "nob"}, {"nd", "nde"}, {"ne", "nep"}, {"ng", "ndo"}, {"nl", "nld"},
    {"nn", "nno"}, {"no", "nor"}, {"nr", "nbl"}, {"nv", "nav"}, {"ny", "nya"}, {"oc", "oci"}, {"oj", "oji"},
    {"om", "orm"}, {"or", "ori"}, {"os", "oss"}, {"pa", "pan"}, {"pe", "per"}, {"pi", "pli"}, {"pl", "pol"},
    {"ps", "pus"}, {"pt", "por"}, {"qu", "que"}, {"rm", "roh"}, {"rn", "run"}, {"ro", "ron"}, {"ru", "rus"},
    {"rw", "kin"}, {"sa", "san"}, {"sc", "srd"}, {"sd", "snd"}, {"se", "sme"}, {"sg", "sag"}, {"si", "sin"},
    {"sk", "slk"}, {"sl", "slv"}, {"sm", "smo"}, {"sn", "sna"}, {"so", "som"}, {"sq", "sqi"}, {"sr", "srp"},
    {"ss", "ssw"}, {"st", "sot"}, {"su", "sun"}, {"sv", "swe"}, {"sw", "swa"}, {"ta", "tam"}, {"te", "tel"},
    {"tg", "tgk"}, {"th", "tha"}, {"ti", "tir"}, {"tk", "tuk"}, {"tl", "tgl"}, {"tn", "tsn"}, {"to", "ton"},
    {"tr", "tur"}, {"ts", "tso"}, {"tt", "tat"}, {"tw", "twi"}, {"ty", "tah"}, {"ug", "uig"}, {"uk", "ukr"},
    {"ur", "urd"}, {"uz", "uzb"}, {"ve", "ven"}, {"vi", "vie"}, {"vo", "vol"}, {"wa", "wln"}, {"wo", "wol"},
    {"xh", "xho"}, {"yi", "yid"}, {"yo", "yor"}, {"za", "zha"}, {"zh", "zho"}, {"zu", "zul"},
};

/* Python's os.path.splitext. */
std::pair<std::string, std::string> splitext(const std::string &path) {
    std::size_t base = path.size();
    while (base > 0 && !is_sep(path[base - 1])) --base;
    std::size_t dot = path.rfind('.');
    if (dot == std::string::npos || dot < base) return {path, ""};
    bool all_dots = true;
    for (std::size_t i = base; i < dot; ++i) all_dots = all_dots && path[i] == '.';
    if (all_dots) return {path, ""};
    return {path.substr(0, dot), path.substr(dot)};
}

/* yt-dlp's determine_ext for a local file name. */
std::string determine_ext(const std::string &name) {
    if (name.find('.') == std::string::npos) return "unknown_video";
    std::string guess = name.substr(0, name.find('?'));
    guess = guess.substr(guess.rfind('.') + 1);
    bool alnum = !guess.empty();
    for (unsigned char c : guess) alnum = alnum && std::isalnum(c) && c < 0x80;
    return alnum ? guess : "unknown_video";
}

/* yt-dlp's _UnsafeExtensionError.ALLOWED_EXTENSIONS. */
const char *const kAllowedExtensions[] = {
    "3g2", "3ga", "3gp", "aac", "ac3", "adts", "aif", "aiff", "alac", "ape", "asf", "ass", "asx", "au", "avi", "avif",
    "bmp", "description", "dfxp", "divx", "dts", "f4a", "f4b", "f4f", "f4m", "f4v", "flac", "flv", "fs", "gif", "heic",
    "ico", "image", "ism", "isma", "ismt", "ismv", "it", "jfif", "jng", "jpe", "jpeg", "jpg", "json", "json3", "jxl",
    "lrc", "m2t", "m2ts", "m2v", "m3u", "m3u8", "m4a", "m4b", "m4r", "m4s", "m4v", "meta", "mhtml", "mid", "mk3d",
    "mka", "mkv", "mng", "mod", "mov", "mp1", "mp2", "mp2v", "mp3", "mp4", "mp4a", "mp4v", "mpa", "mpd", "mpe", "mpeg",
    "mpeg1", "mpeg2", "mpeg4", "mpg", "mpga", "mxf", "oga", "ogg", "ogm", "ogv", "ogx", "opus", "orig", "part", "png",
    "qt", "ra", "rm", "sami", "sbv", "scc", "shn", "smil", "spx", "srt", "srv1", "srv2", "srv3", "ssa", "svg", "swf",
    "temp", "tif", "tiff", "ts", "tt", "ttml", "uncut", "unknown_video", "vid", "vob", "vorbis", "vp9", "vtt", "wav",
    "wbmp", "weba", "webm", "webp", "wma", "wmv", "xm", "xml", "ytdl"};

/* yt-dlp's _UnsafeExtensionError.sanitize_extension. */
std::string sanitize_extension(std::string ext, bool prepend) {
    auto unsafe = [&]() { return PostProcessingError{"unsafe file extension: " + python_repr(Value::string(ext))}; };
    if (ext.find('/') != std::string::npos || ext.find('\\') != std::string::npos) throw unsafe();
    if (!prepend) {
        std::size_t dot = ext.rfind('.');
        std::string last = dot == std::string::npos ? ext : ext.substr(dot + 1);
        if (last == "bin") ext = last = "unknown_video";
        last = lower(last);
        bool ok = false;
        for (const char *a : kAllowedExtensions) ok = ok || last == a;
        if (!ok) throw unsafe();
    }
    return ext;
}

std::optional<double> float_of(const Value *v) {
    if (!v) return std::nullopt;
    if (v->is_number()) return v->as_double();
    if (v->is_string()) return parse_python_float(v->as_string());
    return std::nullopt;
}

/* traverse_obj(obj, keys, casesense=False) for a path of object keys. */
const Value *find_nocase(const Value &obj, const std::vector<std::string> &keys) {
    const Value *cur = &obj;
    for (const std::string &k : keys) {
        if (!cur->is_object()) return nullptr;
        const Value *next = nullptr;
        for (const auto &m : cur->members()) {
            if (lower(m.first) == lower(k)) {
                next = &m.second;
                break;
            }
        }
        if (!next) return nullptr;
        cur = next;
    }
    return cur;
}

bool same_value(const Value &a, const Value &b) {
    if (a.is_number() && b.is_number()) return a.as_double() == b.as_double();
    if (a.type() == Value::Type::Bool && b.is_number()) return (a.as_bool() ? 1.0 : 0.0) == b.as_double();
    if (a.is_string() && b.is_string()) return a.as_string() == b.as_string();
    return false;
}

std::optional<fs::file_time_type> mtime_of(const std::string &path) {
    std::error_code ec;
    auto t = fs::last_write_time(path_from_utf8(path), ec);
    if (ec) return std::nullopt;
    return t;
}

}  // namespace

std::string path_ext(const std::string &path) { return splitext(path).second; }

/* ---- Small helpers ---- */

/* yt-dlp's _change_extension, behind prepend_extension and replace_extension. */
static std::string change_extension(bool prepend, const std::string &filename, const std::string &ext,
                                    const std::string &expected_real_ext) {
    auto [name, real_ext] = splitext(filename);
    std::string base = filename;
    if (expected_real_ext.empty() || (real_ext.size() >= 1 && real_ext.substr(1) == expected_real_ext)) {
        base = name;
        if (prepend && !real_ext.empty()) {
            sanitize_extension(ext, true);
            return base + "." + ext + real_ext;
        }
    }
    return base + "." + sanitize_extension(ext, false);
}

std::string prepend_extension(const std::string &filename, const std::string &ext, const std::string &expected_real_ext) {
    return change_extension(true, filename, ext, expected_real_ext);
}

std::string replace_extension(const std::string &filename, const std::string &ext, const std::string &expected_real_ext) {
    return change_extension(false, filename, ext, expected_real_ext);
}

std::string ffmpeg_filename_argument(const std::string &fn) {
    if (fn.rfind("http://", 0) == 0 || fn.rfind("https://", 0) == 0) return fn;
    return fn == "-" ? fn : "file:" + fn;
}

std::string quote_for_ffmpeg(const std::string &in) {
    std::string s;
    for (char c : in) {
        if (c == '\'') s += "'\\''";
        else s += c;
    }
    /* .replace("'''", "'"), left to right without overlaps. */
    std::string t;
    for (std::size_t i = 0; i < s.size();) {
        if (s.compare(i, 3, "'''") == 0) {
            t += '\'';
            i += 3;
        } else {
            t += s[i++];
        }
    }
    if (t.empty()) return "''";
    t = t[0] == '\'' ? t.substr(1) : "'" + t;
    if (t.empty()) return "'";
    return t.back() == '\'' ? t.substr(0, t.size() - 1) : t + "'";
}

std::vector<std::string> stream_copy_opts(bool copy, const std::string &ext) {
    std::vector<std::string> o = {"-map", "0", "-dn", "-ignore_unknown"};
    if (copy) {
        o.push_back("-c");
        o.push_back("copy");
    }
    if (ext == "mp4" || ext == "mov" || ext == "m4a") {
        o.push_back("-c:s");
        o.push_back("mov_text");
    }
    return o;
}

std::optional<std::string> short2long(const std::string &lang) {
    std::string key = lang.substr(0, 2);
    for (const auto &p : kIso639) {
        if (key == p.first) return std::string(p.second);
    }
    return std::nullopt;
}

std::pair<std::optional<std::string>, std::string> resolve_mapping(const std::string &source, const std::string &mapping) {
    std::string m = lower(mapping);
    std::size_t start = 0;
    for (;;) {
        std::size_t slash = m.find('/', start);
        std::string pair = m.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
        std::size_t gt = pair.find('>');
        if (gt == std::string::npos || strip(pair.substr(0, gt)) == source) {
            std::string target = strip(gt == std::string::npos ? pair : pair.substr(gt + 1));
            if (target == source) return {target, "already is in target format " + source};
            return {target, ""};
        }
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    return {std::nullopt, "could not find a mapping for " + source};
}

std::vector<std::string> shlex_split(const std::string &s) {
    std::vector<std::string> out;
    std::string cur;
    bool in_word = false;
    std::size_t i = 0;
    auto space = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
    while (i < s.size()) {
        char c = s[i];
        if (space(c)) {
            if (in_word) {
                out.push_back(cur);
                cur.clear();
                in_word = false;
            }
            ++i;
        } else if (c == '#' && !in_word) {
            /* A comment runs to the end of the line. */
            while (i < s.size() && s[i] != '\n') ++i;
        } else if (c == '\'') {
            in_word = true;
            std::size_t end = s.find('\'', i + 1);
            if (end == std::string::npos) throw Error(MMRL_ERR_INVALID_ARGUMENT, "No closing quotation");
            cur += s.substr(i + 1, end - i - 1);
            i = end + 1;
        } else if (c == '"') {
            in_word = true;
            ++i;
            for (;;) {
                if (i >= s.size()) throw Error(MMRL_ERR_INVALID_ARGUMENT, "No closing quotation");
                if (s[i] == '"') {
                    ++i;
                    break;
                }
                if (s[i] == '\\' && i + 1 < s.size() && (s[i + 1] == '"' || s[i + 1] == '\\' || s[i + 1] == '$' || s[i + 1] == '`' || s[i + 1] == '\n')) {
                    cur += s[i + 1];
                    i += 2;
                } else {
                    cur += s[i++];
                }
            }
        } else if (c == '\\') {
            in_word = true;
            if (i + 1 >= s.size()) throw Error(MMRL_ERR_INVALID_ARGUMENT, "No escaped character");
            cur += s[i + 1];
            i += 2;
        } else {
            in_word = true;
            cur += c;
            ++i;
        }
    }
    if (in_word) out.push_back(cur);
    return out;
}

void add_postprocessor_args(std::map<std::string, std::vector<std::string>> &args, const std::string &value) {
    /* (?is)(?P<keys>\w+(?:\+\w+)?):(?P<val>.*)$, anchored at the start. */
    auto word = [](unsigned char c) { return std::isalnum(c) || c == '_' || c >= 0x80; };
    std::size_t i = 0;
    while (i < value.size() && word(static_cast<unsigned char>(value[i]))) ++i;
    std::size_t first_end = i;
    if (i < value.size() && value[i] == '+' && first_end > 0) {
        std::size_t j = i + 1;
        while (j < value.size() && word(static_cast<unsigned char>(value[j]))) ++j;
        if (j > i + 1) i = j;
    }
    std::string key, val;
    if (first_end > 0 && i < value.size() && value[i] == ':') {
        key = lower(value.substr(0, i));
        val = value.substr(i + 1);
    } else {
        key = "default-compat"; /* yt-dlp's name until finish_postprocessor_args. */
        val = value;
    }
    args[key] = shlex_split(val);
}

void finish_postprocessor_args(std::map<std::string, std::vector<std::string>> &args) {
    /* As yt-dlp's __init__: arguments given without a name go to "default" unless that was named too. */
    auto it = args.find("default-compat");
    if (it != args.end() && args.find("default") == args.end()) {
        args["default"] = std::move(it->second);
        args.erase(it);
    }
}

/* ---- Finding ffmpeg ---- */

std::string Tools::executable() const {
    auto it = paths.find(basename);
    return it == paths.end() ? std::string() : it->second;
}

std::string Tools::probe_executable() const {
    auto it = paths.find(probe_basename);
    return it == paths.end() ? std::string() : it->second;
}

bool is_outdated_version(const std::string &version, const std::string &limit, bool assume_new) {
    if (version.empty()) return !assume_new;
    auto tuple = [](const std::string &v, std::vector<long long> &out) {
        std::size_t start = 0;
        for (;;) {
            std::size_t end = v.find_first_of("-.", start);
            std::string part = v.substr(start, end == std::string::npos ? std::string::npos : end - start);
            auto n = parse_python_int(part);
            if (!n) return false;
            out.push_back(*n);
            if (end == std::string::npos) return true;
            start = end + 1;
        }
    };
    std::vector<long long> a, b;
    if (!tuple(version, a) || !tuple(limit, b)) return !assume_new;
    return a < b;
}

std::string version_from_output(const std::string &output) {
    static const std::regex version_re(R"(version\s+([-0-9._a-zA-Z]+))");
    std::smatch m;
    std::string ver = std::regex_search(output, m, version_re) ? m[1].str() : "present";
    static const std::regex ubuntu(R"((?:\d+:)?([0-9.]+)-[0-9]+ubuntu[0-9.]+)");
    static const std::regex arch(R"(n([0-9.]+))");
    for (const std::regex *re : {&ubuntu, &arch}) {
        std::smatch v;
        if (std::regex_match(ver, v, *re)) ver = v[1].str();
    }
    return ver;
}

Tools find_tools(const std::optional<std::string> &location, const Runner &run, const Logger &log) {
    Tools t;
    const std::vector<std::string> programs = {"ffmpeg", "ffprobe"};
    if (!location) {
        for (const auto &p : programs) t.paths[p] = p;
    } else if (!file_exists(*location)) {
        if (log) log(Level::Warning, "ffmpeg-location " + *location + " does not exist! Continuing without ffmpeg");
    } else {
        std::string dirname, basename, filename;
        if (is_directory(*location)) {
            dirname = *location;
        } else {
            filename = base_name(*location);
            basename = "ffmpeg";
            for (const auto &p : programs) {
                if (filename.find(p) != std::string::npos) {
                    basename = p;
                    break;
                }
            }
            dirname = dir_name_of_abs(*location);
        }
        for (const auto &p : programs) t.paths[p] = join_path(dirname, p);
        if (!basename.empty() && filename.find(basename) != std::string::npos) {
            for (const auto &p : programs) {
                std::string replaced = filename;
                for (std::size_t pos = 0; (pos = replaced.find(basename, pos)) != std::string::npos; pos += p.size()) {
                    replaced.replace(pos, basename.size(), p);
                }
                std::string path = join_path(dirname, replaced);
                if (file_exists(path)) t.paths[p] = path;
            }
        }
        if (!basename.empty()) t.paths[basename] = *location;
    }

    for (const auto &prog : programs) {
        auto it = t.paths.find(prog);
        if (it == t.paths.end()) continue;
        ProcessResult r = run({it->second, "-bsfs"});
        if (!r.started || r.exit_code != 0) continue;
        std::string out = r.out;
        if (!out.empty() && out.back() != '\n' && !r.err.empty()) out += '\n';
        out += r.err;
        if (out.empty()) continue;
        std::string ver = version_from_output(out);
        if (prog == "ffmpeg") {
            t.basename = prog;
            t.version = ver;
            static const std::regex lavf(R"((?:^|\n)[ \t]+libavformat[ \t]+(?:[0-9. ]+)[ \t]+/[ \t]+([0-9. ]+))");
            std::smatch m;
            std::string runtime;
            if (std::regex_search(out, m, lavf)) {
                for (char c : m[1].str()) {
                    if (c != ' ') runtime += c;
                }
            }
            t.fdk = out.find("--enable-libfdk-aac") != std::string::npos;
            for (const auto &line : split_lines(out)) {
                if (line == "setts") t.setts = true;
            }
            t.needs_adtstoasc = is_outdated_version(runtime, "57.56.100", false);
        } else {
            t.probe_basename = prog;
            t.probe_version = ver;
        }
    }
    return t;
}

/* ---- FFmpeg ---- */

void FFmpeg::to_screen(const std::string &text) const {
    if (c_.log) c_.log(Level::Info, "[" + key_ + "] " + text);
}

void FFmpeg::warn(const std::string &text) const {
    if (c_.log) c_.log(Level::Warning, text);
}

void FFmpeg::debug(const std::string &text) const {
    if (c_.log) c_.log(Level::Debug, text);
}

void FFmpeg::check_version() const {
    if (!c_.tools.available()) {
        throw PostProcessingError{"ffmpeg not found. Please install or provide the path using --ffmpeg-location"};
    }
    if (is_outdated_version(c_.tools.version, "1.0", true)) {
        const std::string &b = c_.tools.basename;
        warn("Your copy of " + b + " is outdated, update " + b + " to version 1.0 or newer if you encounter any errors");
    }
}

std::vector<std::string> FFmpeg::configuration_args(const std::string &exe_in, const std::vector<std::string> &suffixes) const {
    const std::string main = lower(key_), exe = lower(exe_in);
    const std::string root = main == exe ? exe : main + "+" + exe;
    std::vector<std::vector<std::string>> keys;
    bool has_root = false;
    for (const std::string &k : suffixes.empty() ? std::vector<std::string>{""} : suffixes) {
        keys.push_back({root + k});
        if (k.empty()) has_root = true;
    }
    if (has_root) {
        if (main != exe) keys.push_back({main, exe});
        keys.push_back({"default"});
    }
    for (const auto &key_list : keys) {
        std::vector<std::string> args;
        bool found = false;
        for (const auto &k : key_list) {
            auto it = c_.pp_args.find(lower(k));
            if (it != c_.pp_args.end()) {
                found = true;
                args.insert(args.end(), it->second.begin(), it->second.end());
            }
        }
        if (found && !args.empty()) return args;
        if (found) {
            /* Python: a list of empty lists is still truthy, so it is returned. */
            return args;
        }
    }
    return {};
}

std::vector<std::string> FFmpeg::ffmpeg_command(const PathOpts &inputs, const PathOpts &outputs) const {
    std::vector<std::string> cmd = {c_.tools.executable(), "-y"};
    if (c_.tools.basename == "ffmpeg") {
        cmd.push_back("-loglevel");
        cmd.push_back("repeat+info");
    }
    auto make_args = [&](const std::string &file, std::vector<std::string> args, const std::string &name, int number) {
        std::vector<std::string> keys = {"_" + name + std::to_string(number), "_" + name};
        if (name == "o") {
            args.push_back("-movflags");
            args.push_back("+faststart");
            if (number == 1) keys.push_back("");
        }
        auto extra = configuration_args(c_.tools.basename, keys);
        args.insert(args.end(), extra.begin(), extra.end());
        if (name == "i") args.push_back("-i");
        args.push_back(ffmpeg_filename_argument(file));
        return args;
    };
    for (const auto &[type, list] : {std::make_pair(std::string("i"), &inputs), std::make_pair(std::string("o"), &outputs)}) {
        for (std::size_t i = 0; i < list->size(); ++i) {
            const auto &[path, opts] = (*list)[i];
            if (path.empty()) continue;
            auto args = make_args(path, opts, type, static_cast<int>(i + 1));
            cmd.insert(cmd.end(), args.begin(), args.end());
        }
    }
    return cmd;
}

std::string FFmpeg::real_run_ffmpeg(const PathOpts &inputs, const PathOpts &outputs, const std::vector<int> &expected) const {
    check_version();
    std::optional<fs::file_time_type> oldest;
    for (const auto &in : inputs) {
        if (in.first.empty()) continue;
        auto t = mtime_of(in.first);
        if (!t) throw PostProcessingError{"Unable to read " + in.first};
        if (!oldest || *t < *oldest) oldest = t;
    }
    std::vector<std::string> cmd = ffmpeg_command(inputs, outputs);
    debug("ffmpeg command line: " + shell_quote(cmd));
    ProcessResult r = c_.run(cmd);
    if (c_.cancelled) throw Cancelled{};
    if (!r.started) throw PostProcessingError{"Unable to run " + cmd[0]};
    if (std::find(expected.begin(), expected.end(), r.exit_code) == expected.end()) {
        debug(r.err);
        auto lines = split_lines(strip(r.err));
        throw PostProcessingError{lines.empty() ? "ffmpeg exited with code " + std::to_string(r.exit_code) : lines.back()};
    }
    for (const auto &out : outputs) {
        if (out.first.empty() || !oldest) continue;
        std::error_code ec;
        fs::last_write_time(path_from_utf8(out.first), *oldest, ec);
        if (ec) warn("Cannot update utime of file");
    }
    return r.err;
}

std::string FFmpeg::run_ffmpeg_multiple_files(const std::vector<std::string> &inputs, const std::string &out,
                                              const std::vector<std::string> &opts, const std::vector<int> &expected) const {
    PathOpts in;
    for (const auto &p : inputs) in.push_back({p, {}});
    return real_run_ffmpeg(in, {{out, opts}}, expected);
}

std::string FFmpeg::run_ffmpeg(const std::string &path, const std::string &out, const std::vector<std::string> &opts,
                               const std::vector<int> &expected) const {
    return run_ffmpeg_multiple_files({path}, out, opts, expected);
}

std::optional<std::string> FFmpeg::get_audio_codec(const std::string &path) const {
    const bool use_ffprobe = c_.tools.probe_available();
    if (!use_ffprobe && !c_.tools.available()) {
        throw PostProcessingError{"ffprobe and ffmpeg not found. Please install or provide the path using --ffmpeg-location"};
    }
    std::vector<std::string> cmd;
    std::string basename;
    if (use_ffprobe) {
        cmd = {c_.tools.probe_executable(), "-show_streams"};
        basename = c_.tools.probe_basename;
    } else {
        cmd = {c_.tools.executable(), "-i"};
        basename = c_.tools.basename;
    }
    cmd.push_back(ffmpeg_filename_argument(path));
    debug(basename + " command line: " + shell_quote(cmd));
    ProcessResult r = c_.run(cmd);
    if (c_.cancelled) throw Cancelled{};
    if (!r.started || r.exit_code != (use_ffprobe ? 0 : 1)) return std::nullopt;
    if (use_ffprobe) {
        std::optional<std::string> codec;
        std::size_t start = 0;
        const std::string &out = r.out;
        for (;;) {
            std::size_t end = out.find('\n', start);
            std::string line = out.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (line.rfind("codec_name=", 0) == 0) {
                std::string rest = line.substr(11);
                codec = strip(rest.substr(0, rest.find('=')));
            } else if (strip(line) == "codec_type=audio" && codec) {
                return codec;
            }
            if (end == std::string::npos) break;
            start = end + 1;
        }
        return std::nullopt;
    }
    static const std::regex stream(R"(Stream\s*#\d+:\d+(?:\[0x[0-9a-f]+\])?(?:\([a-z]{3}\))?:\s*Audio:\s*([0-9a-z]+))");
    std::smatch m;
    if (std::regex_search(r.err, m, stream)) return m[1].str();
    return std::nullopt;
}

Value FFmpeg::get_metadata_object(const std::string &path, const std::vector<std::string> &opts) const {
    if (c_.tools.probe_basename != "ffprobe") {
        if (c_.tools.probe_available()) warn("Only ffprobe is supported for metadata extraction");
        throw PostProcessingError{"ffprobe not found. Please install or provide the path using --ffmpeg-location"};
    }
    check_version();
    std::vector<std::string> cmd = {c_.tools.probe_executable(), "-hide_banner", "-show_format", "-show_streams",
                                    "-print_format", "json"};
    cmd.insert(cmd.end(), opts.begin(), opts.end());
    cmd.push_back(ffmpeg_filename_argument(path));
    debug("ffprobe command line: " + shell_quote(cmd));
    ProcessResult r = c_.run(cmd);
    if (c_.cancelled) throw Cancelled{};
    Value v;
    if (!r.started || !read_json(r.out, v)) throw PostProcessingError{"ffprobe did not return JSON for " + path};
    return v;
}

std::pair<std::optional<int>, int> FFmpeg::get_stream_number(const std::string &path, const std::vector<std::string> &keys,
                                                             const Value &value) const {
    Value meta = get_metadata_object(path);
    const Value *streams = meta.find("streams");
    if (!streams || streams->type() != Value::Type::Array) throw PostProcessingError{"ffprobe listed no streams for " + path};
    std::optional<int> num;
    const auto &items = streams->items();
    for (std::size_t i = 0; i < items.size(); ++i) {
        const Value *v = find_nocase(items[i], keys);
        if (v && same_value(*v, value)) {
            num = static_cast<int>(i);
            break;
        }
    }
    return {num, static_cast<int>(items.size())};
}

double FFmpeg::real_video_duration(const std::string &path) const {
    try {
        Value meta = get_metadata_object(path);
        const Value *format = meta.find("format");
        auto d = format ? float_of(format->find("duration")) : std::nullopt;
        if (!d || *d == 0.0) throw PostProcessingError{"ffprobe returned empty duration"};
        return *d;
    } catch (const PostProcessingError &e) {
        throw PostProcessingError{"Unable to determine video duration: " + e.message};
    }
}

void FFmpeg::fixup_chapters(Value &info) const {
    Value *chapters = info.find("chapters");
    if (!chapters || chapters->type() != Value::Type::Array || chapters->items().empty()) return;
    Value &last = chapters->items().back();
    if (!last.is_object()) return;
    const Value *end = last.find("end_time");
    if (end && !end->is_null() && !(end->is_number() && end->as_double() == 0.0)) return;
    const Value *fp = info.find("filepath");
    last.set("end_time", Value::number(real_video_duration(fp && fp->is_string() ? fp->as_string() : "")));
}

std::string FFmpeg::force_keyframes(const std::string &filename, std::vector<double> timestamps) const {
    std::vector<double> unique;
    for (double t : timestamps) {
        if (std::find(unique.begin(), unique.end(), t) == unique.end()) unique.push_back(t);
    }
    if (!unique.empty() && unique.front() == 0) unique.erase(unique.begin());
    std::string keyframe_file = prepend_extension(filename, "keyframes.temp");
    to_screen("Re-encoding \"" + filename + "\" with appropriate keyframes");
    std::string list;
    for (std::size_t i = 0; i < unique.size(); ++i) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%.6f", unique[i]);
        if (i) list += ',';
        list += buf;
    }
    auto opts = stream_copy_opts(false, determine_ext(filename));
    opts.push_back("-force_key_frames");
    opts.push_back(list);
    run_ffmpeg(filename, keyframe_file, opts);
    return keyframe_file;
}

std::string concat_spec(const std::vector<std::string> &in_files, const std::vector<Value> &concat_opts) {
    std::string spec = "ffconcat version 1.0\n";
    for (std::size_t i = 0; i < in_files.size(); ++i) {
        spec += "file " + quote_for_ffmpeg(ffmpeg_filename_argument(in_files[i])) + "\n";
        if (i >= concat_opts.size()) continue;
        for (const char *directive : {"inpoint", "outpoint", "duration"}) {
            if (const Value *v = concat_opts[i].find(directive)) spec += std::string(directive) + " " + python_str(*v) + "\n";
        }
    }
    return spec;
}

void FFmpeg::concat_files(const std::vector<std::string> &in_files, const std::string &out_file,
                          const std::vector<Value> &concat_opts) const {
    std::string concat_file = out_file + ".concat";
    debug("Writing concat spec to " + concat_file);
    {
        std::ofstream f(path_from_utf8(concat_file), std::ios::binary);
        f << concat_spec(in_files, concat_opts);
        if (!f) throw PostProcessingError{"Unable to write " + concat_file};
    }
    real_run_ffmpeg({{concat_file, {"-hide_banner", "-nostdin", "-f", "concat", "-safe", "0"}}},
                    {{out_file, stream_copy_opts(true, determine_ext(out_file))}});
    std::error_code ec;
    fs::remove(path_from_utf8(concat_file), ec);
}

}  // namespace pp
}  // namespace mmrl
