/*
 * HLS, DASH and Smooth Streaming manifest parsers, ported from yt-dlp's
 * InfoExtractor (_parse_m3u8_formats_and_subtitles, _parse_mpd_periods,
 * _merge_mpd_periods and _parse_ism_formats_and_subtitles). The output
 * keeps yt-dlp's field names so tests/manifest_test.cpp can compare it with
 * yt-dlp's own output; adapter.cpp turns it into media tables.
 */
#include "manifest.hpp"

#include "internal.hpp"
#include "xml.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <stdexcept>

namespace mmrl {

namespace {

[[noreturn]] void fail(const std::string &message) { throw std::runtime_error(message); }

/* str.isspace() for ASCII, which includes the separators 0x1c to 0x1f. */
bool is_ascii_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f' || (c >= 0x1c && c <= 0x1f);
}

bool is_digit(char c) { return c >= '0' && c <= '9'; }

std::string_view strip(std::string_view s) {
    while (!s.empty() && is_ascii_space(s.front())) s.remove_prefix(1);
    while (!s.empty() && is_ascii_space(s.back())) s.remove_suffix(1);
    return s;
}

bool starts_with(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }

bool is_http_prefix(std::string_view s) { return starts_with(s, "http://") || starts_with(s, "https://"); }

std::string lower(std::string_view s) {
    std::string out(s);
    for (char &c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

/* Python's urljoin for the joins manifests need. MMRL's resolver also tidies the result
   (lowercase host, dot segments); if it cannot resolve, the reference is kept as it is. */
std::string url_join(const std::string &base, std::string_view ref) {
    if (std::optional<std::string> r = resolve_url(base, ref)) return *r;
    return std::string(ref);
}

/* yt-dlp's join_nonempty: falsy items (None, "", 0) are left out. */
std::string join_nonempty(std::initializer_list<std::optional<std::string>> items, std::string_view delim = "-") {
    std::string out;
    for (const auto &item : items) {
        if (!item || item->empty()) continue;
        if (!out.empty()) out += delim;
        out += *item;
    }
    return out;
}

std::optional<std::string> int_string(std::optional<long long> v) {
    if (!v || *v == 0) return std::nullopt;
    return std::to_string(*v);
}

Value opt_string(const std::optional<std::string> &s) { return s ? Value::string(*s) : Value(); }
Value opt_number(std::optional<double> d) { return d ? Value::number(*d) : Value(); }
Value opt_integer(std::optional<long long> v) { return v ? Value::integer(*v) : Value(); }

std::optional<long long> int_or_none(const std::string *s) {
    if (!s) return std::nullopt;
    return parse_python_int(*s);
}

std::optional<double> float_or_none(const std::string *s, double scale = 1.0) {
    if (!s) return std::nullopt;
    std::optional<double> v = parse_python_float(*s);
    if (!v) return std::nullopt;
    return *v / scale;
}

/* yt-dlp's float_or_none(v, scale): a scale below 1 becomes a whole multiplier, int(1 / scale), so
   0.5 / 0.0015 gives 0.5 * 666 = 333 there, not 333.33. */
double scaled(double v, double scale) {
    if (scale < 1) {
        if (scale == 0) fail("division by zero in a manifest duration");
        double inverse = 1.0 / scale;
        if (!std::isfinite(inverse)) fail("manifest duration is out of range");
        return v * std::trunc(inverse);
    }
    return v / scale;
}

/* Python's '%d' % value for a float: truncates; nan and infinities raise. */
std::string percent_d(double v) {
    if (!std::isfinite(v)) fail("cannot convert a bandwidth of " + std::to_string(v) + " to an integer");
    double t = std::trunc(v);
    if (std::fabs(t) < 9.2e18) return std::to_string(static_cast<long long>(t));
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.0f", t);
    return buf;
}

/* Python's round(x, 2): the exact binary value rounded to two decimals, ties to even. printf rounds
   the same way. */
double round2(double x) {
    char buf[512];
    std::snprintf(buf, sizeof buf, "%.2f", x);
    return std::strtod(buf, nullptr);
}

}  // namespace

/* ---- mimetype2ext ---- */

std::optional<std::string> mimetype2ext_known(std::string_view mt, std::string *subtype_out) {
    static const std::map<std::string, std::string, std::less<>> kMap = {
        {"3gpp", "3gp"},
        {"mp2t", "ts"},
        {"mp4", "mp4"},
        {"mpeg", "mpeg"},
        {"mpegurl", "m3u8"},
        {"quicktime", "mov"},
        {"webm", "webm"},
        {"vp9", "vp9"},
        {"video/ogg", "ogv"},
        {"x-flv", "flv"},
        {"x-m4v", "m4v"},
        {"x-matroska", "mkv"},
        {"x-mng", "mng"},
        {"x-mp4-fragmented", "mp4"},
        {"x-ms-asf", "asf"},
        {"x-ms-wmv", "wmv"},
        {"x-msvideo", "avi"},
        {"vnd.dlna.mpeg-tts", "mpeg"},
        {"dash+xml", "mpd"},
        {"f4m+xml", "f4m"},
        {"hds+xml", "f4m"},
        {"vnd.apple.mpegurl", "m3u8"},
        {"vnd.ms-sstr+xml", "ism"},
        {"x-mpegurl", "m3u8"},
        {"audio/mp4", "m4a"},
        {"audio/mpeg", "mp3"},
        {"audio/webm", "webm"},
        {"audio/x-matroska", "mka"},
        {"audio/x-mpegurl", "m3u"},
        {"aacp", "aac"},
        {"flac", "flac"},
        {"midi", "mid"},
        {"ogg", "ogg"},
        {"wav", "wav"},
        {"wave", "wav"},
        {"x-aac", "aac"},
        {"x-flac", "flac"},
        {"x-m4a", "m4a"},
        {"x-realaudio", "ra"},
        {"x-wav", "wav"},
        {"avif", "avif"},
        {"bmp", "bmp"},
        {"gif", "gif"},
        {"jpeg", "jpg"},
        {"png", "png"},
        {"svg+xml", "svg"},
        {"tiff", "tif"},
        {"vnd.wap.wbmp", "wbmp"},
        {"webp", "webp"},
        {"x-icon", "ico"},
        {"x-jng", "jng"},
        {"x-ms-bmp", "bmp"},
        {"filmstrip+json", "fs"},
        {"smptett+xml", "tt"},
        {"ttaf+xml", "dfxp"},
        {"ttml+xml", "ttml"},
        {"x-ms-sami", "sami"},
        {"x-subrip", "srt"},
        {"x-srt", "srt"},
        {"gzip", "gz"},
        {"json", "json"},
        {"xml", "xml"},
        {"zip", "zip"},
    };
    std::string mimetype = lower(strip(mt.substr(0, mt.find(';'))));
    std::size_t slash = mimetype.rfind('/');
    std::string subtype = slash == std::string::npos ? mimetype : mimetype.substr(slash + 1);
    std::string last_plus = subtype.substr(subtype.rfind('+') == std::string::npos ? 0 : subtype.rfind('+') + 1);
    for (const std::string &key : {mimetype, subtype, last_plus}) {
        auto it = kMap.find(key);
        if (it != kMap.end() && !it->second.empty()) return it->second;
    }
    if (subtype_out) *subtype_out = subtype;
    return std::nullopt;
}

std::string mimetype2ext(std::string_view mt) {
    std::string subtype;
    if (auto ext = mimetype2ext_known(mt, &subtype)) return *ext;
    std::replace(subtype.begin(), subtype.end(), '+', '.');
    return subtype;
}

namespace {

std::string determine_ext(std::string_view url) { return url_determine_ext(url); }

/* ---- Python %-formatting with a mapping, for DASH segment templates ---- */

std::string format_mapping(std::string_view t, const std::map<std::string, std::optional<long long>, std::less<>> &values) {
    std::string out;
    for (std::size_t i = 0; i < t.size();) {
        char c = t[i];
        if (c != '%') {
            out += c;
            ++i;
            continue;
        }
        if (i + 1 >= t.size()) fail("incomplete format in a segment template");
        if (t[i + 1] == '%') {
            out += '%';
            i += 2;
            continue;
        }
        if (t[i + 1] != '(') fail("a segment template format needs a name");
        std::size_t close = t.find(')', i + 2);
        if (close == std::string_view::npos) fail("incomplete format key in a segment template");
        std::string_view key = t.substr(i + 2, close - i - 2);
        std::size_t j = close + 1;
        bool left = false, plus = false, space = false, alt = false, zero = false;
        for (; j < t.size(); ++j) {
            char f = t[j];
            if (f == '-') left = true;
            else if (f == '+') plus = true;
            else if (f == ' ') space = true;
            else if (f == '#') alt = true;
            else if (f == '0') zero = true;
            else break;
        }
        std::size_t width = 0;
        while (j < t.size() && is_digit(t[j])) {
            width = width * 10 + static_cast<std::size_t>(t[j] - '0');
            if (width > 4096) fail("segment template width is too large");
            ++j;
        }
        std::optional<std::size_t> precision;
        if (j < t.size() && t[j] == '.') {
            ++j;
            std::size_t p = 0;
            while (j < t.size() && is_digit(t[j])) {
                p = p * 10 + static_cast<std::size_t>(t[j] - '0');
                if (p > 4096) fail("segment template precision is too large");
                ++j;
            }
            precision = p;
        }
        if (j < t.size() && (t[j] == 'h' || t[j] == 'l' || t[j] == 'L')) ++j;
        if (j >= t.size()) fail("incomplete format in a segment template");
        char type = t[j];
        i = j + 1;
        auto it = values.find(key);
        if (it == values.end()) fail("segment template uses an unknown name: " + std::string(key));
        const std::optional<long long> &v = it->second;
        std::string body;
        std::string sign;
        if (type == 's' || type == 'r' || type == 'a') {
            body = v ? std::to_string(*v) : "None";
            if (precision && body.size() > *precision) body.resize(*precision);
            zero = false;
        } else if (type == 'd' || type == 'i' || type == 'u' || type == 'x' || type == 'X' || type == 'o') {
            if (!v) fail("segment template needs a number it does not have");
            long long n = *v;
            unsigned long long mag = n < 0 ? 0ull - static_cast<unsigned long long>(n) : static_cast<unsigned long long>(n);
            if (n < 0) sign = "-";
            else if (plus) sign = "+";
            else if (space) sign = " ";
            char buf[32];
            if (type == 'x' || type == 'X') std::snprintf(buf, sizeof buf, type == 'x' ? "%llx" : "%llX", mag);
            else if (type == 'o') std::snprintf(buf, sizeof buf, "%llo", mag);
            else std::snprintf(buf, sizeof buf, "%llu", mag);
            body = buf;
            if (precision && body.size() < *precision) body.insert(0, *precision - body.size(), '0');
            if (alt && type == 'x') sign += "0x";
            else if (alt && type == 'X') sign += "0X";
            else if (alt && type == 'o') sign += "0o";
        } else {
            fail(std::string("segment template uses an unsupported format type '") + type + "'");
        }
        std::size_t len = sign.size() + body.size();
        if (len >= width) {
            out += sign + body;
        } else if (left) {
            out += sign + body + std::string(width - len, ' ');
        } else if (zero) {
            out += sign + std::string(width - len, '0') + body;
        } else {
            out += std::string(width - len, ' ') + sign + body;
        }
    }
    return out;
}

/* ---- HLS ---- */

struct Attributes {
    std::vector<std::pair<std::string, std::string>> items;
    const std::string *get(std::string_view key) const {
        const std::string *found = nullptr;
        for (const auto &kv : items) {
            if (kv.first == key) found = &kv.second; /* A dict keeps the last value. */
        }
        return found;
    }
    std::optional<std::string> opt(std::string_view key) const {
        const std::string *v = get(key);
        return v ? std::optional<std::string>(*v) : std::nullopt;
    }
};

bool key_char(char c) { return (c >= 'A' && c <= 'Z') || is_digit(c) || c == '-'; }

}  // namespace

std::vector<std::string_view> split_lines(std::string_view s) {
    std::vector<std::string_view> lines;
    std::size_t start = 0, i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        std::size_t len = 0;
        if (c == '\r') len = (i + 1 < s.size() && s[i + 1] == '\n') ? 2 : 1;
        else if (c == '\n' || c == '\v' || c == '\f' || c == 0x1c || c == 0x1d || c == 0x1e) len = 1;
        else if (c == 0xC2 && i + 1 < s.size() && static_cast<unsigned char>(s[i + 1]) == 0x85) len = 2;
        else if (c == 0xE2 && i + 2 < s.size() && static_cast<unsigned char>(s[i + 1]) == 0x80 &&
                 (static_cast<unsigned char>(s[i + 2]) == 0xA8 || static_cast<unsigned char>(s[i + 2]) == 0xA9)) len = 3;
        if (len) {
            lines.push_back(s.substr(start, i - start));
            i += len;
            start = i;
        } else {
            ++i;
        }
    }
    if (start < s.size()) lines.push_back(s.substr(start));
    return lines;
}

std::vector<std::pair<std::string, std::string>> parse_m3u8_attributes(std::string_view s) {
    /* re.findall(r'(?P<key>[A-Z0-9-]+)=(?P<val>"[^"]+"|[^",]+)(?:,|$)', s) */
    std::vector<std::pair<std::string, std::string>> out;
    std::size_t i = 0;
    while (i < s.size()) {
        std::size_t k = i;
        while (k < s.size() && key_char(s[k])) ++k;
        if (k == i) {
            ++i;
            continue;
        }
        /* Any start inside this run ends at the same place, so a failure skips the run. */
        std::size_t next = k + 1;
        if (k >= s.size() || s[k] != '=') {
            i = next;
            continue;
        }
        std::size_t v = k + 1;
        std::size_t end = std::string_view::npos;
        std::string value;
        if (v < s.size() && s[v] == '"') {
            std::size_t q = s.find('"', v + 1);
            if (q != std::string_view::npos && q > v + 1 && (q + 1 == s.size() || s[q + 1] == ',')) {
                value = std::string(s.substr(v + 1, q - v - 1));
                end = q + 1;
            }
        } else {
            std::size_t e = v;
            while (e < s.size() && s[e] != '"' && s[e] != ',') ++e;
            if (e > v && (e == s.size() || s[e] == ',')) {
                value = std::string(s.substr(v, e - v));
                end = e;
            }
        }
        if (end == std::string_view::npos) {
            i = next;
            continue;
        }
        out.emplace_back(std::string(s.substr(i, k - i)), std::move(value));
        i = end < s.size() ? end + 1 : end;
    }
    return out;
}

bool hls_has_drm(std::string_view doc) {
    /* '.' in the regex stops at '\n' only. */
    std::size_t start = 0;
    while (start <= doc.size()) {
        std::size_t nl = doc.find('\n', start);
        std::string_view line = doc.substr(start, nl == std::string_view::npos ? std::string_view::npos : nl - start);
        if (line.find("#EXT-X-FAXS-CM:") != std::string_view::npos) return true;
        for (std::string_view tag : {std::string_view("#EXT-X-KEY:"), std::string_view("#EXT-X-SESSION-KEY:")}) {
            std::size_t p = line.find(tag);
            if (p == std::string_view::npos) continue;
            std::string_view rest = line.substr(p + tag.size());
            if (rest.find("URI=\"skd://") != std::string_view::npos ||
                rest.find("KEYFORMAT=\"com.apple.streamingkeydelivery\"") != std::string_view::npos ||
                rest.find("KEYFORMAT=\"com.microsoft.playready\"") != std::string_view::npos) {
                return true;
            }
        }
        if (nl == std::string_view::npos) break;
        start = nl + 1;
    }
    return false;
}

Value parse_codecs(std::string_view codecs_str) {
    Value out = Value::object();
    if (codecs_str.empty()) return out;
    /* codecs_str.strip().strip(',').split(','), each stripped, empties dropped. */
    std::string_view s = strip(codecs_str);
    while (!s.empty() && s.front() == ',') s.remove_prefix(1);
    while (!s.empty() && s.back() == ',') s.remove_suffix(1);
    std::vector<std::string> split;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == ',') {
            std::string_view part = strip(s.substr(start, i - start));
            if (!part.empty()) split.emplace_back(part);
            start = i + 1;
        }
    }
    std::optional<std::string> vcodec, acodec, scodec, hdr;
    for (std::string full : split) {
        /* Lowercase up to the first dot. */
        std::size_t dot = full.find('.');
        for (std::size_t i = 0; i < (dot == std::string::npos ? full.size() : dot); ++i) {
            if (full[i] >= 'A' && full[i] <= 'Z') full[i] = static_cast<char>(full[i] - 'A' + 'a');
        }
        /* re.sub(r'0+(?=\d)', '', full).split('.') */
        std::string squeezed;
        for (std::size_t i = 0; i < full.size();) {
            if (full[i] == '0') {
                std::size_t j = i;
                while (j < full.size() && full[j] == '0') ++j;
                if (j < full.size() && is_digit(full[j])) {
                    i = j;
                    continue;
                }
                /* Only the zeros followed by a digit go: one zero of the run stays. */
                squeezed += '0';
                i = j;
                continue;
            }
            squeezed += full[i++];
        }
        std::vector<std::string> parts;
        start = 0;
        for (std::size_t i = 0; i <= squeezed.size(); ++i) {
            if (i == squeezed.size() || squeezed[i] == '.') {
                parts.push_back(squeezed.substr(start, i - start));
                start = i + 1;
            }
        }
        const std::string &p0 = parts[0];
        static const char *const kVideo[] = {"avc1", "avc2", "avc3", "avc4", "vp9", "vp8", "hev1", "hev2", "h263",
                                             "h264", "mp4v", "hvc1", "av1", "theora", "dvh1", "dvhe"};
        static const char *const kAudio[] = {"flac", "mp4a", "opus", "vorbis", "mp3", "aac", "ac-4",
                                             "ac-3", "ec-3", "eac3", "dtsc", "dtse", "dtsh", "dtsl"};
        auto in = [&](const char *const *list, std::size_t n) {
            for (std::size_t i = 0; i < n; ++i) {
                if (p0 == list[i]) return true;
            }
            return false;
        };
        if (in(kVideo, sizeof kVideo / sizeof *kVideo)) {
            if (vcodec) continue;
            vcodec = full;
            if (p0 == "dvh1" || p0 == "dvhe") hdr = "DV";
            else if (p0 == "av1" && parts.size() > 3 && parts[3] == "10") hdr = "HDR10";
            else if (parts.size() >= 2 && p0 == "vp9" && parts[1] == "2") hdr = "HDR10";
        } else if (in(kAudio, sizeof kAudio / sizeof *kAudio)) {
            if (!acodec) acodec = full;
        } else if (p0 == "stpp" || p0 == "wvtt") {
            if (!scodec) scodec = full;
        }
    }
    if (vcodec || acodec || scodec) {
        out.set("vcodec", Value::string(vcodec ? *vcodec : "none"));
        out.set("acodec", Value::string(acodec ? *acodec : "none"));
        out.set("dynamic_range", opt_string(hdr));
        if (scodec) out.set("scodec", Value::string(*scodec));
    } else if (split.size() == 2) {
        out.set("vcodec", Value::string(split[0]));
        out.set("acodec", Value::string(split[1]));
    }
    return out;
}

std::optional<double> parse_duration(std::string_view input) {
    std::string_view s = strip(input);
    if (s.empty()) return std::nullopt;
    std::optional<std::string> days, hours, mins, secs, ms;

    auto digits_at = [&](std::size_t pos) {
        std::size_t e = pos;
        while (e < s.size() && is_digit(s[e])) ++e;
        return e;
    };
    auto ends_after = [&](std::size_t pos) {
        if (pos < s.size() && s[pos] == 'Z') ++pos;
        return pos == s.size();
    };

    /* (((days:)?hours:)?mins:)? secs ([.:]ms)? Z? $, tried in the regex's order. */
    bool matched = false;
    for (int groups = 3; groups >= 0 && !matched; --groups) {
        std::size_t pos = 0;
        std::vector<std::string> nums;
        bool ok = true;
        for (int g = 0; g < groups; ++g) {
            std::size_t e = digits_at(pos);
            if (e == pos || e >= s.size() || s[e] != ':') {
                ok = false;
                break;
            }
            nums.emplace_back(s.substr(pos, e - pos));
            pos = e + 1;
        }
        if (!ok) continue;
        std::size_t run = digits_at(pos) - pos;
        if (run == 0) continue;
        std::size_t max_secs = groups > 0 ? std::min<std::size_t>(run, 2) : run;
        for (std::size_t len = max_secs; len >= 1 && !matched; --len) {
            std::size_t after = pos + len;
            /* ([.:][0-9]+)? greedy, then without. */
            if (after < s.size() && (s[after] == '.' || s[after] == ':')) {
                std::size_t me = digits_at(after + 1);
                for (std::size_t end = me; end > after + 1 && !matched; --end) {
                    if (ends_after(end)) {
                        matched = true;
                        secs = std::string(s.substr(pos, len));
                        ms = std::string(s.substr(after, end - after));
                    }
                }
            }
            if (!matched && ends_after(after)) {
                matched = true;
                secs = std::string(s.substr(pos, len));
            }
        }
        if (matched) {
            if (groups == 3) days = nums[0], hours = nums[1], mins = nums[2];
            else if (groups == 2) hours = nums[0], mins = nums[1];
            else if (groups == 1) mins = nums[0];
        }
    }

    if (!matched) {
        std::string l = lower(s);
        std::size_t pos = 0;
        auto skip_ws = [&](std::size_t &p) {
            while (p < l.size() && is_ascii_space(l[p])) ++p;
        };
        auto word = [&](std::size_t &p, std::initializer_list<const char *> options) {
            /* Longest option first. */
            std::size_t best = 0;
            for (const char *o : options) {
                std::string_view w(o);
                if (l.compare(p, w.size(), w) == 0 && w.size() > best) best = w.size();
            }
            if (best == 0) return false;
            p += best;
            return true;
        };
        /* One "N unit,? " item. */
        auto item = [&](std::size_t &p, std::initializer_list<const char *> units, std::string *num) {
            std::size_t q = p;
            std::size_t e = q;
            while (e < l.size() && is_digit(l[e])) ++e;
            if (e == q) return false;
            std::string n = l.substr(q, e - q);
            q = e;
            skip_ws(q);
            if (!word(q, units)) return false;
            if (q < l.size() && l[q] == ',') ++q;
            skip_ws(q);
            if (num) *num = n;
            p = q;
            return true;
        };
        /* (?:P? years? months? weeks? days? T)? */
        {
            std::size_t q = 0;
            if (q < l.size() && l[q] == 'p') ++q;
            item(q, {"y", "year", "years"}, nullptr);
            item(q, {"m", "month", "months"}, nullptr);
            item(q, {"w", "week", "weeks"}, nullptr);
            std::string d;
            bool has_days = item(q, {"d", "day", "days"}, &d);
            if (q < l.size() && l[q] == 't') {
                pos = q + 1;
                if (has_days) days = d;
            }
        }
        std::string h, m;
        if (item(pos, {"h", "hr", "hrs", "hour", "hours"}, &h)) hours = h;
        if (item(pos, {"m", "min", "mins", "minute", "minutes"}, &m)) mins = m;
        {
            std::size_t q = pos;
            std::size_t e = q;
            while (e < l.size() && is_digit(l[e])) ++e;
            if (e > q) {
                std::string sec = l.substr(q, e - q);
                std::size_t r = e;
                std::optional<std::string> frac;
                if (r < l.size() && l[r] == '.') {
                    std::size_t fe = r + 1;
                    while (fe < l.size() && is_digit(l[fe])) ++fe;
                    if (fe > r + 1) {
                        frac = l.substr(r, fe - r);
                        r = fe;
                    }
                }
                skip_ws(r);
                if (word(r, {"s", "sec", "secs", "second", "seconds"})) {
                    skip_ws(r);
                    secs = sec;
                    ms = frac;
                    pos = r;
                }
            }
        }
        if (pos < l.size() && l[pos] == 'z') ++pos;
        if (pos == l.size()) {
            matched = true;
        } else {
            days = hours = mins = secs = ms = std::nullopt;
            /* (hours: [0-9.]+ \s* hours?) | (mins: [0-9.]+ \s* (mins?\.?|minutes?) \s*) then Z? $ */
            std::size_t e = 0;
            while (e < l.size() && (is_digit(l[e]) || l[e] == '.')) ++e;
            if (e == 0) return std::nullopt;
            std::string num = l.substr(0, e);
            std::size_t q = e;
            skip_ws(q);
            std::size_t hq = q;
            if (word(hq, {"hour", "hours"})) {
                if (hq < l.size() && l[hq] == 'z') ++hq;
                if (hq == l.size()) {
                    hours = num;
                    matched = true;
                }
            }
            if (!matched) {
                std::size_t mq = q;
                if (word(mq, {"min", "mins", "min.", "mins.", "minute", "minutes"})) {
                    skip_ws(mq);
                    if (mq < l.size() && l[mq] == 'z') ++mq;
                    if (mq == l.size()) {
                        mins = num;
                        matched = true;
                    }
                }
            }
            if (!matched) return std::nullopt;
        }
    }

    double total = 0;
    auto add = [&](const std::optional<std::string> &part, double mult) {
        if (!part) return true;
        std::string text = *part;
        std::replace(text.begin(), text.end(), ':', '.');
        std::optional<double> v = parse_python_float(text);
        if (!v) return false;
        total += *v * mult;
        return true;
    };
    if (!add(days, 86400) || !add(hours, 3600) || !add(mins, 60) || !add(secs, 1) || !add(ms, 1)) return std::nullopt;
    return total;
}

namespace {

/* ---- HLS master playlists ---- */

struct HlsFormat {
    ManifestFormat f;
    std::optional<std::string> audio_group_id;
};

Value field_or_null(const Value &o, std::string_view key) {
    const Value *v = o.find(std::string(key));
    return v ? *v : Value();
}

}  // namespace

ManifestResult parse_m3u8(std::string_view doc, const std::string &m3u8_url, const ManifestOptions &options) {
    ManifestResult result;
    bool has_drm = hls_has_drm(doc);
    auto format_url = [&](std::string_view u) {
        if (is_http_prefix(u)) return std::string(u);
        return url_join(m3u8_url, u);
    };
    const std::vector<std::string_view> lines = split_lines(doc);

    /* yt-dlp's _extract_m3u8_playlist_indices: [None] unless --hls-split-discontinuity, when it is one index
       for each #EXT-X-DISCONTINUITY plus one, read from the playlist itself or fetched from its URL. */
    auto count_parts = [](std::string_view playlist) {
        long long n = 1;
        for (std::string_view line : split_lines(playlist)) n += starts_with(line, "#EXT-X-DISCONTINUITY") ? 1 : 0;
        return n;
    };
    auto indices = [&](const std::optional<std::string> &url, std::optional<std::string_view> playlist) {
        std::vector<std::optional<long long>> out;
        if (!options.split_discontinuity) {
            out.emplace_back();
            return out;
        }
        long long n = 0;
        if (playlist) {
            n = count_parts(*playlist);
        } else if (url) {
            if (!options.fetch_playlist) throw std::runtime_error("cannot fetch m3u8 playlist information");
            n = count_parts(options.fetch_playlist(*url));
        }
        for (long long i = 0; i < n; ++i) out.emplace_back(i);
        return out;
    };
    /* join_nonempty leaves out index 0, as it does every falsy value. */
    auto index_part = [](const std::optional<long long> &idx) {
        return idx && *idx ? std::optional<std::string>(std::to_string(*idx)) : std::nullopt;
    };
    auto index_value = [](const std::optional<long long> &idx) { return idx ? Value::integer(*idx) : Value(); };

    if (doc.find("#EXT-X-TARGETDURATION") != std::string_view::npos) {
        for (const auto &idx : indices(std::nullopt, doc)) {
        ManifestFormat f;
        f.fields.set("format_id", Value::string(join_nonempty({options.id, index_part(idx)})));
        f.fields.set("format_index", index_value(idx));
        f.fields.set("url", Value::string(m3u8_url));
        f.fields.set("ext", opt_string(options.ext));
        f.fields.set("protocol", Value::string("m3u8_native"));
        f.fields.set("preference", opt_number(options.preference));
        f.fields.set("quality", opt_number(options.quality));
        f.fields.set("has_drm", Value::boolean(has_drm));
        result.formats.push_back(std::move(f));
        }
        return result;
    }

    std::vector<HlsFormat> formats;
    std::vector<std::pair<std::string, std::vector<Attributes>>> groups;
    auto find_group = [&](const std::string &id) -> const std::vector<Attributes> * {
        for (const auto &g : groups) {
            if (g.first == id) return &g.second;
        }
        return nullptr;
    };

    for (std::string_view line : lines) {
        if (!starts_with(line, "#EXT-X-MEDIA:")) continue;
        Attributes media{parse_m3u8_attributes(line)};
        std::optional<std::string> type = media.opt("TYPE"), group_id = media.opt("GROUP-ID"), name = media.opt("NAME");
        if (!type || !group_id || !name) continue;
        bool added = false;
        for (auto &g : groups) {
            if (g.first == *group_id) {
                g.second.push_back(media);
                added = true;
            }
        }
        if (!added) groups.push_back({*group_id, {media}});
        if (*type == "SUBTITLES") {
            const std::string *uri = media.get("URI");
            if (!uri) continue;
            std::string url = format_url(*uri);
            ManifestFormat sub;
            std::string ext = determine_ext(url);
            sub.fields.set("url", Value::string(url));
            if (ext == "m3u8") {
                sub.fields.set("ext", Value::string("vtt"));
                sub.fields.set("protocol", Value::string("m3u8_native"));
            } else {
                sub.fields.set("ext", Value::string(ext));
            }
            const std::string *lang = media.get("LANGUAGE");
            result.subtitles.emplace_back(lang ? *lang : "und", std::move(sub));
        }
        if (*type != "VIDEO" && *type != "AUDIO") continue;
        const std::string *media_url = media.get("URI");
        if (!media_url) continue;
        std::string manifest_url = format_url(*media_url);
        bool is_audio = *type == "AUDIO";
        const std::string *def = media.get("DEFAULT");
        const std::string *autoselect = media.get("AUTOSELECT");
        bool is_alternate = (def && *def == "NO") || (autoselect && *autoselect == "NO");
        for (const auto &idx : indices(manifest_url, std::nullopt)) {
        HlsFormat hf;
        Value &f = hf.f.fields;
        f.set("format_id", Value::string(join_nonempty({options.id, group_id, name, index_part(idx)})));
        f.set("format_note", Value::string(*name));
        f.set("format_index", index_value(idx));
        f.set("url", Value::string(manifest_url));
        f.set("manifest_url", Value::string(m3u8_url));
        f.set("language", opt_string(media.opt("LANGUAGE")));
        f.set("ext", opt_string(options.ext));
        f.set("protocol", Value::string("m3u8_native"));
        f.set("preference", opt_number(options.preference));
        f.set("quality", opt_number(options.quality));
        f.set("has_drm", Value::boolean(has_drm));
        f.set("vcodec", is_audio ? Value::string("none") : Value());
        f.set("source_preference", is_audio && is_alternate ? Value::integer(-2) : Value());
        if (is_audio && !is_alternate) hf.audio_group_id = *group_id;
        formats.push_back(std::move(hf));
        }
    }

    Attributes last;
    for (std::string_view line : lines) {
        if (starts_with(line, "#EXT-X-STREAM-INF:")) {
            last = Attributes{parse_m3u8_attributes(line)};
            continue;
        }
        if (starts_with(line, "#") || strip(line).empty()) continue;

        std::optional<double> tbr;
        if (const std::string *avg = last.get("AVERAGE-BANDWIDTH")) tbr = float_or_none(avg, 1000);
        else tbr = float_or_none(last.get("BANDWIDTH"), 1000);
        std::string manifest_url = format_url(strip(line));

        for (const auto &idx : indices(manifest_url, std::nullopt)) {
        std::optional<std::string> middle;
        if (!options.live) {
            std::optional<std::string> stream_name;
            if (const std::string *n = last.get("NAME")) {
                stream_name = *n;
            } else if (const std::string *vg = last.get("VIDEO")) {
                const std::vector<Attributes> *group = find_group(*vg);
                if (!group) stream_name = *vg;
                else if (const std::string *rn = (*group)[0].get("NAME")) stream_name = *rn;
                else stream_name = *vg;
            }
            if (stream_name && !stream_name->empty()) middle = *stream_name;
            else middle = (tbr && *tbr != 0) ? percent_d(*tbr) : std::to_string(formats.size());
        }
        HlsFormat hf;
        Value &f = hf.f.fields;
        f.set("format_id", Value::string(join_nonempty({options.id, middle, index_part(idx)})));
        f.set("format_index", index_value(idx));
        f.set("url", Value::string(manifest_url));
        f.set("manifest_url", Value::string(m3u8_url));
        f.set("tbr", opt_number(tbr));
        f.set("ext", opt_string(options.ext));
        f.set("fps", opt_number(float_or_none(last.get("FRAME-RATE"))));
        f.set("protocol", Value::string("m3u8_native"));
        f.set("preference", opt_number(options.preference));
        f.set("quality", opt_number(options.quality));
        f.set("has_drm", Value::boolean(has_drm));
        if (const std::string *yt = last.get("YT-EXT-AUDIO-CONTENT-ID"); yt && !yt->empty()) {
            f.set("language", Value::string(yt->substr(0, yt->find('.'))));
        }
        if (const std::string *res = last.get("RESOLUTION"); res && !res->empty()) {
            /* re.search(r'(?P<width>\d+)[xX](?P<height>\d+)') */
            for (std::size_t i = 0; i < res->size(); ++i) {
                if (!is_digit((*res)[i])) continue;
                std::size_t e = i;
                while (e < res->size() && is_digit((*res)[e])) ++e;
                if (e < res->size() && ((*res)[e] == 'x' || (*res)[e] == 'X') && e + 1 < res->size() && is_digit((*res)[e + 1])) {
                    std::size_t h = e + 1;
                    while (h < res->size() && is_digit((*res)[h])) ++h;
                    auto w = parse_python_int(res->substr(i, e - i));
                    auto hh = parse_python_int(res->substr(e + 1, h - e - 1));
                    if (w && hh) {
                        f.set("width", Value::integer(*w));
                        f.set("height", Value::integer(*hh));
                    }
                    break;
                }
                i = e; /* A run that does not match cannot match from inside either. */
            }
        }
        {
            /* Unified Streaming: re.search(r'audio.*?(?:%3D|=)(\d+)(?:-video.*?(?:%3D|=)(\d+))?', url) */
            auto eq_digits = [&](std::size_t from, std::size_t &num_start, std::size_t &num_end) {
                for (std::size_t q = from; q < manifest_url.size(); ++q) {
                    std::size_t d = std::string::npos;
                    if (manifest_url.compare(q, 3, "%3D") == 0) d = q + 3;
                    else if (manifest_url[q] == '=') d = q + 1;
                    if (d != std::string::npos && d < manifest_url.size() && is_digit(manifest_url[d])) {
                        std::size_t e = d;
                        while (e < manifest_url.size() && is_digit(manifest_url[e])) ++e;
                        num_start = d;
                        num_end = e;
                        return true;
                    }
                    if (manifest_url[q] == '\n') return false;
                }
                return false;
            };
            std::size_t a = manifest_url.find("audio");
            std::size_t s1, e1;
            if (a != std::string::npos && eq_digits(a + 5, s1, e1)) {
                std::optional<double> abr = parse_python_float(manifest_url.substr(s1, e1 - s1));
                std::optional<double> vbr;
                if (manifest_url.compare(e1, 6, "-video") == 0) {
                    std::size_t s2, e2;
                    if (eq_digits(e1 + 6, s2, e2)) vbr = parse_python_float(manifest_url.substr(s2, e2 - s2));
                }
                f.set("vbr", vbr ? Value::number(*vbr / 1000) : Value());
                f.set("abr", abr ? Value::number(*abr / 1000) : Value());
            }
        }
        Value codecs = parse_codecs(last.get("CODECS") ? *last.get("CODECS") : std::string());
        for (const auto &m : codecs.members()) f.set(m.first, m.second);
        const std::string *audio_group_id = last.get("AUDIO");
        auto vcodec_of = [&]() {
            const Value *v = f.find("vcodec");
            return v && v->is_string() ? v->as_string() : std::string();
        };
        if (audio_group_id && !audio_group_id->empty() && !codecs.members().empty() && vcodec_of() != "none") {
            hf.audio_group_id = *audio_group_id;
            const std::vector<Attributes> *group = find_group(*audio_group_id);
            if (group && (*group)[0].get("URI") && !(*group)[0].get("URI")->empty()) f.set("acodec", Value::string("none"));
        }
        const Value *ext = f.find("ext");
        if (!ext || ext->is_null() || (ext->is_string() && ext->as_string().empty())) {
            f.set("ext", Value::string(vcodec_of() == "none" ? "m4a" : "mp4"));
        }
        HlsFormat copy_source = hf;
        formats.push_back(std::move(hf));

        if (const std::string *progressive = last.get("PROGRESSIVE-URI"); progressive && !progressive->empty()) {
            HlsFormat http = copy_source;
            Value fields = Value::object();
            for (const auto &m : http.f.fields.members()) {
                if (m.first != "manifest_url") fields.set(m.first, m.second);
            }
            std::string id = fields.find("format_id")->as_string();
            for (std::size_t p = 0; (p = id.find("hls-", p)) != std::string::npos; p += 5) id.replace(p, 4, "http-");
            fields.set("format_id", Value::string(id));
            fields.set("protocol", Value::string("http"));
            fields.set("url", Value::string(*progressive));
            http.f.fields = std::move(fields);
            formats.push_back(std::move(http));
        }
        }
        last = Attributes{};
    }

    /* Audio groups ranked by the video formats that use them. */
    std::vector<const HlsFormat *> with_group;
    for (const auto &hf : formats) {
        const Value *v = hf.f.fields.find("vcodec");
        bool vnone = v && v->is_string() && v->as_string() == "none";
        if (!vnone && hf.audio_group_id && !hf.audio_group_id->empty()) with_group.push_back(&hf);
    }
    auto num = [](const Value &o, const char *key) {
        const Value *v = o.find(key);
        return v && v->is_number() ? v->as_double() : 0.0;
    };
    std::stable_sort(with_group.begin(), with_group.end(), [&](const HlsFormat *a, const HlsFormat *b) {
        double ta = num(a->f.fields, "tbr"), tb = num(b->f.fields, "tbr");
        if (ta != tb) return ta < tb;
        return num(a->f.fields, "width") < num(b->f.fields, "width");
    });
    std::vector<std::string> ranked;
    for (const HlsFormat *hf : with_group) {
        if (std::find(ranked.begin(), ranked.end(), *hf->audio_group_id) == ranked.end()) ranked.push_back(*hf->audio_group_id);
    }
    for (auto &hf : formats) {
        Value &f = hf.f.fields;
        const Value *v = f.find("vcodec");
        bool vnone = v && v->is_string() && v->as_string() == "none";
        if (ranked.size() > 1 && hf.audio_group_id && !hf.audio_group_id->empty() && vnone) {
            const std::string &gid = *hf.audio_group_id;
            long long index = std::find(ranked.begin(), ranked.end(), gid) - ranked.begin();
            if (index >= static_cast<long long>(ranked.size())) index = -1;
            f.set("source_preference", Value::integer(index));
            std::optional<std::string> label;
            if (gid == ranked.front()) label = "low";
            if (gid == ranked.back()) label = "high";
            Value note = field_or_null(f, "format_note");
            std::optional<std::string> old = note.is_string() ? std::optional<std::string>(note.as_string()) : std::nullopt;
            f.set("format_note", Value::string(join_nonempty({old, label}, ", ")));
        }
        result.formats.push_back(std::move(hf.f));
    }
    return result;
}

/* ---- DASH ---- */

namespace {

struct SegmentInfo {
    std::optional<long long> total_number;
    std::optional<std::vector<std::array<long long, 3>>> s; /* t, d, r */
    long long start_number = 1;
    long long timescale = 1;
    std::optional<double> segment_duration;
    std::optional<std::string> initialization_url;
    std::optional<std::vector<std::string>> segment_urls;
    std::optional<std::string> media;
    std::optional<std::string> initialization;
};

long long required_int(const xml::Element &e, const char *name) {
    const std::string *v = e.attribute(name);
    if (!v) fail(std::string("DASH manifest element ") + e.name + " has no " + name);
    std::optional<long long> n = parse_python_int(*v);
    if (!n) fail(std::string("DASH manifest attribute ") + name + " is not an integer");
    return *n;
}

class MpdParser {
public:
    MpdParser(const xml::Element &doc, std::optional<std::string> mpd_id, std::string base, std::string url)
        : doc_(doc), mpd_id_(std::move(mpd_id)), mpd_base_url_(std::move(base)), mpd_url_(std::move(url)) {
        ns_ = doc.name == "MPD" ? doc.ns : std::string();
        /* yt-dlp reads the namespace only from a root named MPD (any case). */
        if (lower(doc.name) == "mpd") ns_ = doc.ns;
    }

    struct Period {
        std::vector<ManifestFormat> formats;
        std::vector<std::pair<std::string, ManifestFormat>> subtitles;
    };

    std::vector<Period> run() {
        std::vector<Period> periods;
        std::optional<double> mpd_duration;
        if (const std::string *d = doc_.attribute("mediaPresentationDuration")) mpd_duration = parse_duration(*d);
        std::map<std::string, long long> stream_numbers;
        for (const xml::Element *period : doc_.find_all(ns_, "Period")) {
            Period entry;
            std::optional<double> period_duration;
            if (const std::string *d = period->attribute("duration")) period_duration = parse_duration(*d);
            if (!period_duration || *period_duration == 0) period_duration = mpd_duration;
            SegmentInfo period_ms = segment_info(*period, SegmentInfo{});
            for (const xml::Element *adaptation_set : period->find_all(ns_, "AdaptationSet")) {
                SegmentInfo set_ms = segment_info(*adaptation_set, period_ms);
                for (const xml::Element *representation : adaptation_set->find_all(ns_, "Representation")) {
                    representation_(*period, *adaptation_set, *representation, set_ms, period_duration, stream_numbers, entry);
                }
            }
            periods.push_back(std::move(entry));
        }
        return periods;
    }

private:
    bool drm_protected(const xml::Element &e) const { return e.find(ns_, "ContentProtection") != nullptr; }

    SegmentInfo segment_info(const xml::Element &element, const SegmentInfo &parent) const {
        SegmentInfo ms = parent;
        auto common = [&](const xml::Element &source) {
            if (const xml::Element *timeline = source.find(ns_, "SegmentTimeline")) {
                std::vector<const xml::Element *> s_e = timeline->find_all(ns_, "S");
                if (!s_e.empty()) {
                    long long total = 0;
                    std::vector<std::array<long long, 3>> s;
                    for (const xml::Element *item : s_e) {
                        long long r = 0, t = 0;
                        if (const std::string *rv = item->attribute("r")) {
                            auto n = parse_python_int(*rv);
                            if (!n) fail("DASH manifest S@r is not an integer");
                            r = *n;
                        }
                        if (const std::string *tv = item->attribute("t")) {
                            auto n = parse_python_int(*tv);
                            if (!n) fail("DASH manifest S@t is not an integer");
                            t = *n;
                        }
                        long long d = required_int(*item, "d");
                        if (r < 0 || r > static_cast<long long>(kMaxFragments)) {
                            /* A negative repeat runs to the period's end in DASH; yt-dlp repeats nothing. */
                            if (r > 0) fail("DASH manifest has too many segments");
                        }
                        total += 1 + r;
                        if (total > static_cast<long long>(kMaxFragments)) fail("DASH manifest has too many segments");
                        s.push_back({t, d, r});
                    }
                    ms.total_number = total;
                    ms.s = std::move(s);
                }
            }
            if (const std::string *v = source.attribute("startNumber"); v && !v->empty()) {
                auto n = parse_python_int(*v);
                if (!n) fail("DASH manifest startNumber is not an integer");
                ms.start_number = *n;
            }
            if (const std::string *v = source.attribute("timescale"); v && !v->empty()) {
                auto n = parse_python_int(*v);
                if (!n) fail("DASH manifest timescale is not an integer");
                ms.timescale = *n;
            }
            if (const std::string *v = source.attribute("duration"); v && !v->empty()) {
                auto n = parse_python_float(*v);
                if (!n) fail("DASH manifest duration is not a number");
                ms.segment_duration = *n;
            }
        };
        auto initialization = [&](const xml::Element &source) {
            if (const xml::Element *init = source.find(ns_, "Initialization")) {
                const std::string *u = init->attribute("sourceURL");
                if (!u) fail("DASH manifest Initialization has no sourceURL");
                ms.initialization_url = *u;
            }
        };
        if (const xml::Element *list = element.find(ns_, "SegmentList")) {
            common(*list);
            initialization(*list);
            std::vector<const xml::Element *> urls = list->find_all(ns_, "SegmentURL");
            if (!urls.empty()) {
                if (urls.size() > kMaxFragments) fail("DASH manifest has too many segments");
                std::vector<std::string> media;
                for (const xml::Element *u : urls) {
                    const std::string *m = u->attribute("media");
                    if (!m) fail("DASH manifest SegmentURL has no media");
                    media.push_back(*m);
                }
                ms.segment_urls = std::move(media);
            }
        } else if (const xml::Element *tmpl = element.find(ns_, "SegmentTemplate")) {
            common(*tmpl);
            if (const std::string *m = tmpl->attribute("media"); m && !m->empty()) ms.media = *m;
            if (const std::string *i = tmpl->attribute("initialization"); i && !i->empty()) ms.initialization = *i;
            else initialization(*tmpl);
        }
        return ms;
    }

    static std::string prepare_template(const std::string &tmpl_in, const std::optional<std::string> &representation_id,
                                        std::initializer_list<const char *> identifiers) {
        std::string tmpl = tmpl_in;
        if (representation_id) {
            for (std::size_t p = 0; (p = tmpl.find("$RepresentationID$", p)) != std::string::npos;) {
                tmpl.replace(p, 18, *representation_id);
                p += representation_id->size();
            }
        }
        std::string t;
        bool in_template = false;
        for (char c : tmpl) {
            t += c;
            if (c == '$') in_template = !in_template;
            else if (c == '%' && !in_template) t += c;
        }
        /* re.sub(r'\$(ids)\$', r'%(\1)d', t), then re.sub(r'\$(ids)%([^$]+)\$', r'%(\1)\2', t). */
        auto sub = [&](bool with_format) {
            std::string out;
            std::size_t i = 0;
            while (i < t.size()) {
                if (t[i] == '$') {
                    bool done = false;
                    for (const char *id : identifiers) {
                        std::size_t n = std::char_traits<char>::length(id);
                        if (t.compare(i + 1, n, id) != 0) continue;
                        std::size_t after = i + 1 + n;
                        if (!with_format) {
                            if (after < t.size() && t[after] == '$') {
                                out += "%(" + std::string(id) + ")d";
                                i = after + 1;
                                done = true;
                            }
                        } else if (after < t.size() && t[after] == '%') {
                            std::size_t close = t.find('$', after + 1);
                            if (close != std::string::npos && close > after + 1) {
                                out += "%(" + std::string(id) + ")" + t.substr(after + 1, close - after - 1);
                                i = close + 1;
                                done = true;
                            }
                        }
                        if (done) break;
                    }
                    if (done) continue;
                }
                out += t[i++];
            }
            t = std::move(out);
        };
        sub(false);
        sub(true);
        std::string out;
        for (std::size_t i = 0; i < t.size(); ++i) {
            if (t[i] == '$' && i + 1 < t.size() && t[i + 1] == '$') {
                out += '$';
                ++i;
            } else {
                out += t[i];
            }
        }
        return out;
    }

    static bool is_url(const std::string &s) { return is_http_prefix(s); }

    void representation_(const xml::Element &period, const xml::Element &adaptation_set, const xml::Element &representation,
                         const SegmentInfo &set_ms, std::optional<double> &period_duration,
                         std::map<std::string, long long> &stream_numbers, Period &entry) {
        std::vector<std::pair<std::string, std::string>> attrib = adaptation_set.attributes;
        for (const auto &a : representation.attributes) {
            bool replaced = false;
            for (auto &b : attrib) {
                if (b.first == a.first) {
                    b.second = a.second;
                    replaced = true;
                }
            }
            if (!replaced) attrib.push_back(a);
        }
        auto get = [&](std::string_view key) -> const std::string * {
            for (const auto &a : attrib) {
                if (a.first == key) return &a.second;
            }
            return nullptr;
        };
        const std::string *mime_ptr = get("mimeType");
        if (!mime_ptr) fail("DASH manifest Representation has no mimeType");
        const std::string mime_type = *mime_ptr;
        std::string content_type = get("contentType") ? *get("contentType") : mime_type.substr(0, mime_type.find('/'));
        std::string codec_str = get("codecs") ? *get("codecs") : std::string();
        std::optional<std::string> supplemental;
        if (const std::string *s = get("{urn:scte:dash:scte214-extensions}supplementalCodecs")) supplemental = *s;
        Value codecs = Value::object();
        if (mime_type == "application/x-rawcc") codecs.set("scodec", Value::string(codec_str));
        else codecs = parse_codecs(codec_str);
        auto codec_is = [&](const char *key) {
            const Value *v = codecs.find(key);
            if (!v) return false;
            return !(v->is_string() && v->as_string() == "none");
        };
        if (content_type != "video" && content_type != "audio" && content_type != "text") {
            if (mime_type == "image/avif" || mime_type == "image/jpeg") content_type = mime_type;
            else if (codec_is("vcodec")) content_type = "video";
            else if (codec_is("acodec")) content_type = "audio";
            else if (codec_is("scodec")) content_type = "text";
            else {
                std::string ext = mimetype2ext(mime_type);
                if (ext == "tt" || ext == "dfxp" || ext == "ttml" || ext == "xml" || ext == "json") content_type = "text";
                else return; /* yt-dlp warns about an unknown MIME type and skips it. */
            }
        }

        std::string base_url;
        for (const xml::Element *element : {&representation, &adaptation_set, &period, &doc_}) {
            const xml::Element *b = element->find(ns_, "BaseURL");
            if (b && b->has_text) {
                base_url = b->text + base_url;
                if (is_url(base_url)) break;
            }
        }
        if (!mpd_base_url_.empty() && starts_with(base_url, "/")) {
            base_url = url_join(mpd_base_url_, base_url);
        } else if (!mpd_base_url_.empty() && !is_url(base_url)) {
            std::string b = mpd_base_url_;
            if (b.back() != '/') b += '/';
            base_url = b + base_url;
        }
        std::optional<std::string> representation_id;
        if (const std::string *id = get("id")) representation_id = *id;
        std::optional<std::string> lang;
        if (const std::string *l = get("lang")) lang = *l;
        const xml::Element *url_el = representation.find(ns_, "BaseURL");
        std::optional<long long> filesize =
            url_el ? int_or_none(url_el->attribute("{http://youtube.com/yt/2012/10/10}contentLength")) : std::nullopt;
        std::optional<long long> bandwidth = int_or_none(get("bandwidth"));
        std::string format_id = representation_id ? *representation_id : content_type;
        if (mpd_id_ && !mpd_id_->empty()) format_id = *mpd_id_ + "-" + format_id;

        ManifestFormat mf;
        Value &f = mf.fields;
        if (content_type == "video" || content_type == "audio") {
            f.set("format_id", Value::string(format_id));
            f.set("manifest_url", opt_string(mpd_url_.empty() ? std::nullopt : std::optional<std::string>(mpd_url_)));
            f.set("ext", Value::string(mimetype2ext(mime_type)));
            std::optional<long long> width = int_or_none(get("width")), height = int_or_none(get("height"));
            f.set("width", opt_integer(width));
            f.set("height", opt_integer(height));
            f.set("tbr", bandwidth ? Value::number(static_cast<double>(*bandwidth) / 1000.0) : Value());
            f.set("asr", opt_integer(int_or_none(get("audioSamplingRate"))));
            f.set("fps", opt_integer(int_or_none(get("frameRate"))));
            bool no_lang = !lang || *lang == "mul" || *lang == "und" || *lang == "zxx" || *lang == "mis";
            f.set("language", no_lang ? Value() : Value::string(*lang));
            f.set("format_note", Value::string(join_nonempty({"DASH " + content_type, supplemental}, ", ")));
            f.set("filesize", opt_integer(filesize));
            f.set("container", Value::string(mimetype2ext(mime_type) + "_dash"));
            for (const auto &m : codecs.members()) f.set(m.first, m.second);
            if (content_type == "video" && width.value_or(0) > 0 && height.value_or(0) > 0) {
                double ratio = static_cast<double>(*width) / static_cast<double>(*height);
                f.set("aspect_ratio", Value::number(round2(ratio)));
                const std::string *sar = get("sar");
                if (sar) {
                    std::size_t colon = sar->find(':');
                    bool digits = colon != std::string::npos && colon > 0 && colon + 1 < sar->size() &&
                                  std::all_of(sar->begin(), sar->begin() + static_cast<long>(colon), is_digit) &&
                                  std::all_of(sar->begin() + static_cast<long>(colon) + 1, sar->end(), is_digit);
                    if (digits) {
                        auto a = parse_python_int(sar->substr(0, colon)), b = parse_python_int(sar->substr(colon + 1));
                        if (a && b && *b != 0) {
                            double r = static_cast<double>(*width) * static_cast<double>(*a) /
                                       (static_cast<double>(*height) * static_cast<double>(*b));
                            if (r > 0) f.set("aspect_ratio", Value::number(round2(r)));
                        }
                    }
                }
            }
        } else if (content_type == "text") {
            f.set("ext", Value::string(mimetype2ext(mime_type)));
            f.set("manifest_url", opt_string(mpd_url_.empty() ? std::nullopt : std::optional<std::string>(mpd_url_)));
            f.set("filesize", opt_integer(filesize));
        } else {
            f.set("format_id", Value::string(format_id));
            f.set("ext", Value::string("mhtml"));
            f.set("manifest_url", opt_string(mpd_url_.empty() ? std::nullopt : std::optional<std::string>(mpd_url_)));
            f.set("format_note", Value::string("DASH storyboards (" + mimetype2ext(mime_type) + ")"));
            f.set("acodec", Value::string("none"));
            f.set("vcodec", Value::string("none"));
        }
        if (drm_protected(adaptation_set) || drm_protected(representation)) f.set("has_drm", Value::boolean(true));

        SegmentInfo ms = segment_info(representation, set_ms);
        if (ms.initialization) {
            std::string tmpl = prepare_template(*ms.initialization, representation_id, {"Bandwidth"});
            ms.initialization_url = format_mapping(tmpl, {{"Bandwidth", bandwidth}});
        }
        auto location_is_path = [](const std::string &l) { return !is_url(l); };
        auto timescaled = [&](double v) { return scaled(v, static_cast<double>(ms.timescale)); };

        std::optional<FragmentList> fragments;
        if (!ms.segment_urls && ms.media) {
            std::string media_template = prepare_template(*ms.media, representation_id, {"Number", "Bandwidth", "Time"});
            bool is_path = location_is_path(media_template);
            FragmentList list;
            if (media_template.find("%(Number") != std::string::npos && !ms.s) {
                std::optional<double> segment_duration;
                if (!ms.total_number && ms.segment_duration) {
                    segment_duration = timescaled(*ms.segment_duration);
                    double count = 0;
                    if (period_duration) count = scaled(*period_duration, *segment_duration);
                    if (!std::isfinite(count) || count > static_cast<double>(kMaxFragments)) fail("DASH manifest has too many segments");
                    ms.total_number = static_cast<long long>(std::ceil(count));
                }
                if (!ms.total_number) fail("DASH manifest gives no segment count or duration");
                if (*ms.total_number > static_cast<long long>(kMaxFragments)) fail("DASH manifest has too many segments");
                for (long long n = ms.start_number; n < *ms.total_number + ms.start_number; ++n) {
                    list.push_back({format_mapping(media_template, {{"Number", n}, {"Bandwidth", bandwidth}}), is_path, segment_duration});
                }
            } else {
                long long segment_time = 0;
                std::optional<long long> segment_d;
                long long segment_number = ms.start_number;
                auto add = [&]() {
                    if (list.size() >= kMaxFragments) fail("DASH manifest has too many segments");
                    std::optional<double> d;
                    if (segment_d) d = timescaled(static_cast<double>(*segment_d));
                    list.push_back({format_mapping(media_template,
                                                   {{"Time", segment_time}, {"Bandwidth", bandwidth}, {"Number", segment_number}}),
                                    is_path, d});
                };
                if (!ms.s) fail("DASH manifest segment template has no timeline");
                for (const auto &s : *ms.s) {
                    if (s[0]) segment_time = s[0];
                    segment_d = s[1];
                    add();
                    ++segment_number;
                    for (long long k = 0; k < s[2]; ++k) {
                        segment_time += *segment_d;
                        add();
                        ++segment_number;
                    }
                    segment_time += *segment_d;
                }
            }
            fragments = std::move(list);
        } else if (ms.segment_urls && ms.s) {
            FragmentList list;
            std::size_t index = 0;
            for (const auto &s : *ms.s) {
                std::optional<double> duration = timescaled(static_cast<double>(s[1]));
                for (long long k = 0; k < s[2] + 1; ++k) {
                    if (index >= ms.segment_urls->size()) fail("DASH manifest has fewer segment URLs than its timeline");
                    const std::string &u = (*ms.segment_urls)[index++];
                    list.push_back({u, location_is_path(u), duration});
                }
            }
            fragments = std::move(list);
        } else if (ms.segment_urls) {
            FragmentList list;
            std::optional<double> segment_duration;
            if (ms.segment_duration) segment_duration = timescaled(*ms.segment_duration);
            for (const std::string &u : *ms.segment_urls) {
                Fragment frag{u, location_is_path(u), std::nullopt};
                if (segment_duration && *segment_duration != 0) frag.duration = segment_duration;
                list.push_back(std::move(frag));
            }
            fragments = std::move(list);
        }

        if (fragments) {
            f.set("url", Value::string(!mpd_url_.empty() ? mpd_url_ : base_url));
            f.set("fragment_base_url", Value::string(base_url));
            bool image = mime_type == "image/avif" || mime_type == "image/jpeg";
            f.set("protocol", Value::string(image ? "mhtml" : "http_dash_segments"));
            auto list = std::make_shared<FragmentList>();
            if (ms.initialization_url) {
                const Value *url = f.find("url");
                if (!url || !url->is_string() || url->as_string().empty()) f.set("url", Value::string(*ms.initialization_url));
                list->push_back({*ms.initialization_url, location_is_path(*ms.initialization_url), std::nullopt});
            }
            if (!period_duration || *period_duration == 0) {
                /* try_get(sum of durations, float): None when one is missing, and also for an empty
                   list, whose sum is the integer 0. */
                double sum = 0;
                bool all = !fragments->empty();
                for (const Fragment &frag : *fragments) {
                    if (!frag.duration) {
                        all = false;
                        break;
                    }
                    sum += *frag.duration;
                }
                period_duration = all ? std::optional<double>(sum) : std::nullopt;
            }
            list->insert(list->end(), fragments->begin(), fragments->end());
            mf.fragments = std::move(list);
        } else {
            f.set("url", Value::string(base_url));
        }

        if (content_type == "video" || content_type == "audio" || content_type == "image/avif" || content_type == "image/jpeg") {
            const std::string &url = f.find("url")->as_string();
            f.set("manifest_stream_number", Value::integer(stream_numbers[url]++));
            entry.formats.push_back(std::move(mf));
        } else if (content_type == "text") {
            entry.subtitles.emplace_back(lang && !lang->empty() ? *lang : "und", std::move(mf));
        }
    }

    const xml::Element &doc_;
    std::string ns_;
    std::optional<std::string> mpd_id_;
    std::string mpd_base_url_;
    std::string mpd_url_;
};

/* A key over a format's values in order, as _merge_mpd_periods' tuple; 1, 1.0 and True compare equal there. */
std::string merge_key(const Value &fields) {
    std::string key;
    for (const auto &m : fields.members()) {
        if (m.first == "format_id" || m.first == "manifest_stream_number") continue;
        const Value &v = m.second;
        switch (v.type()) {
            case Value::Type::Null: key += "N;"; break;
            case Value::Type::Bool: key += v.as_bool() ? "n1;" : "n0;"; break;
            case Value::Type::Int:
            case Value::Type::Double: key += "n" + python_float(v.as_double()) + ";"; break;
            case Value::Type::String: key += "s" + std::to_string(v.as_string().size()) + ":" + v.as_string() + ";"; break;
            default: {
                std::string json;
                write_json(v, json);
                key += "o" + json + ";";
                break;
            }
        }
    }
    return key;
}

}  // namespace

ManifestResult parse_mpd(std::string_view doc, const std::string &mpd_url, const ManifestOptions &options) {
    std::unique_ptr<xml::Element> root = xml::parse(doc);
    if (!options.dynamic_mpd) {
        const std::string *type = root->attribute("type");
        if (type && *type == "dynamic") return {};
    }
    /* base_url(): re.match(r'https?://[^?#]+/', url) */
    std::string mpd_base_url;
    if (is_http_prefix(mpd_url)) {
        std::size_t scheme_end = mpd_url.find("://") + 3;
        std::size_t stop = mpd_url.find_first_of("?#", scheme_end);
        std::string head = mpd_url.substr(0, stop);
        std::size_t slash = head.rfind('/');
        if (slash != std::string::npos && slash > scheme_end) mpd_base_url = head.substr(0, slash + 1);
        else mpd_base_url = head + "/";
    }
    MpdParser parser(*root, options.id, mpd_base_url, mpd_url);
    std::vector<MpdParser::Period> periods = parser.run();

    ManifestResult result;
    std::vector<std::string> keys;
    for (auto &period : periods) {
        for (auto &f : period.formats) {
            f.fields.set("is_dash_periods", Value::boolean(true));
            std::string key = merge_key(f.fields);
            auto it = std::find(keys.begin(), keys.end(), key);
            if (it == keys.end()) {
                keys.push_back(key);
                result.formats.push_back(std::move(f));
            } else if (f.fragments) {
                ManifestFormat &first = result.formats[static_cast<std::size_t>(it - keys.begin())];
                auto merged = std::make_shared<FragmentList>();
                if (first.fragments) *merged = *first.fragments;
                if (merged->size() + f.fragments->size() > kMaxFragments) fail("DASH manifest has too many segments");
                merged->insert(merged->end(), f.fragments->begin(), f.fragments->end());
                first.fragments = std::move(merged);
            }
        }
        for (auto &s : period.subtitles) result.subtitles.push_back(std::move(s));
    }
    return result;
}

/* ---- Smooth Streaming ---- */

namespace {

std::optional<std::string> iso639_short2long(std::string_view code) {
    static const char kMap[] =
        "aaaar ababk aeave afafr akaka amamh anarg arara asasm avava ayaym azaze babak bebel bgbul bhbih bibis bmbam "
        "bnben bobod brbre bsbos cacat ceche chcha cocos crcre csces cuchu cvchv cycym dadan dedeu dvdiv dzdzo eeewe "
        "elell eneng eoepo esspa etest eueus fafas ffful fifin fjfij fofao frfra fyfry gagle gdgla glglg gngrn guguj "
        "gvglv hahau heheb iwheb hihin hohmo hrhrv hthat huhun hyhye hzher iaina idind inind ieile igibo iiiii ikipk "
        "ioido isisl itita iuiku jajpn jvjav kakat kgkon kikik kjkua kkkaz klkal kmkhm knkan kokor krkau kskas kukur "
        "kvkom kwcor kykir lalat lbltz lglug lilim lnlin lolao ltlit lulub lvlav mgmlg mhmah mimri mkmkd mlmal mnmon "
        "mrmar msmsa mtmlt mymya nanau nbnob ndnde nenep ngndo nlnld nnnno nonor nrnbl nvnav nynya ococi ojoji omorm "
        "orori ososs papan peper pipli plpol pspus ptpor quque rmroh rnrun roron rurus rwkin sasan scsrd sdsnd sesme "
        "sgsag sisin skslk slslv smsmo snsna sosom sqsqi srsrp ssssw stsot susun svswe swswa tatam tetel tgtgk ththa "
        "titir tktuk tltgl tntsn toton trtur tstso tttat twtwi tytah uguig ukukr ururd uzuzb veven vivie vovol wawln "
        "wowol xhxho yiyid jiyid yoyor zazha zhzho zuzul";
    /* code[:2], by characters; the table's keys are ASCII. */
    if (code.size() < 2) return std::nullopt;
    std::string_view two = code.substr(0, 2);
    std::string_view map(kMap);
    for (std::size_t i = 0; i + 5 <= map.size(); i += 6) {
        if (map.substr(i, 2) == two) return std::string(map.substr(i + 2, 3));
    }
    return std::nullopt;
}

std::size_t utf8_length(std::string_view s) {
    std::size_t n = 0;
    for (char c : s) {
        if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++n;
    }
    return n;
}

std::string replace_all(std::string s, std::string_view from, std::string_view to) {
    for (std::size_t p = 0; (p = s.find(from, p)) != std::string::npos; p += to.size()) s.replace(p, from.size(), to);
    return s;
}

}  // namespace

ManifestResult parse_ism(std::string_view doc, const std::string &ism_url, const ManifestOptions &options) {
    std::unique_ptr<xml::Element> root = xml::parse(doc);
    ManifestResult result;
    if (const std::string *live = root->attribute("IsLive"); live && *live == "TRUE") return result;
    const std::string *duration_attr = root->attribute("Duration");
    if (!duration_attr) fail("Smooth Streaming manifest has no Duration");
    std::optional<long long> duration = parse_python_int(*duration_attr);
    if (!duration) fail("Smooth Streaming manifest Duration is not an integer");
    long long timescale = 0;
    if (auto ts = int_or_none(root->attribute("TimeScale"))) timescale = *ts;
    if (timescale == 0) timescale = 10000000;
    bool has_drm = root->find("", "Protection") != nullptr;

    static const char kStartTime[] = "MMRL-START-TIME-0d5b1f";
    for (const xml::Element *stream : root->find_all("", "StreamIndex")) {
        const std::string *type_attr = stream->attribute("Type");
        std::string stream_type = type_attr ? *type_attr : std::string();
        if (stream_type != "video" && stream_type != "audio" && stream_type != "text") continue;
        const std::string *url_pattern = stream->attribute("Url");
        if (!url_pattern) fail("Smooth Streaming StreamIndex has no Url");
        long long stream_timescale = 0;
        if (auto ts = int_or_none(stream->attribute("TimeScale"))) stream_timescale = *ts;
        if (stream_timescale == 0) stream_timescale = timescale;
        /* Python's floor division. */
        auto floordiv = [](long long a, long long b) {
            long long q = a / b;
            if ((a % b != 0) && ((a < 0) != (b < 0))) --q;
            return q;
        };
        long double scaled = static_cast<long double>(*duration) * static_cast<long double>(stream_timescale);
        if (scaled > static_cast<long double>(std::numeric_limits<long long>::max()) ||
            scaled < static_cast<long double>(std::numeric_limits<long long>::min())) {
            fail("Smooth Streaming duration is too large");
        }
        long long stream_duration = floordiv(*duration * stream_timescale, timescale);
        std::optional<std::string> stream_name;
        if (const std::string *n = stream->attribute("Name")) stream_name = *n;
        std::string stream_language = stream->attribute("Language") && !stream->attribute("Language")->empty()
                                          ? *stream->attribute("Language")
                                          : "und";
        if (utf8_length(stream_language) != 3) stream_language = iso639_short2long(stream_language).value_or("und");

        std::vector<const xml::Element *> stream_fragments = stream->find_all("", "c");
        for (const xml::Element *track : stream->find_all("", "QualityLevel")) {
            std::optional<std::string> fourcc;
            if (const std::string *fc = track->attribute("FourCC"); fc && !fc->empty()) {
                fourcc = *fc;
            } else if (const std::string *tag = track->attribute("AudioTag")) {
                if (*tag == "255") fourcc = "AACL";
                else if (*tag == "65534") fourcc = "EC-3";
            }
            if (!fourcc || (*fourcc != "H264" && *fourcc != "AVC1" && *fourcc != "AACL" && *fourcc != "TTML" && *fourcc != "EC-3")) {
                continue; /* yt-dlp warns that the codec is not supported. */
            }
            const std::string *bitrate_attr = track->attribute("Bitrate");
            if (!bitrate_attr) fail("Smooth Streaming QualityLevel has no Bitrate");
            std::optional<long long> bitrate = parse_python_int(*bitrate_attr);
            if (!bitrate) fail("Smooth Streaming Bitrate is not an integer");
            long long tbr = floordiv(*bitrate, 1000);
            const std::string *mw = track->attribute("MaxWidth");
            const std::string *mh = track->attribute("MaxHeight");
            std::optional<long long> width = int_or_none(mw && !mw->empty() ? mw : track->attribute("Width"));
            std::optional<long long> height = int_or_none(mh && !mh->empty() ? mh : track->attribute("Height"));
            std::optional<long long> sampling_rate = int_or_none(track->attribute("SamplingRate"));

            std::string pattern = *url_pattern;
            pattern = replace_all(pattern, "{Bitrate}", *bitrate_attr);
            pattern = replace_all(pattern, "{bitrate}", *bitrate_attr);
            pattern = replace_all(pattern, "{start time}", kStartTime);
            pattern = replace_all(pattern, "{start_time}", kStartTime);
            std::string track_url_pattern = url_join(ism_url, pattern);

            auto fragments = std::make_shared<FragmentList>();
            long long time = 0;
            for (std::size_t i = 0; i < stream_fragments.size(); ++i) {
                const xml::Element &c = *stream_fragments[i];
                if (auto t = int_or_none(c.attribute("t")); t && *t != 0) time = *t;
                long long repeat = 1;
                if (auto r = int_or_none(c.attribute("r")); r && *r != 0) repeat = *r;
                std::optional<long long> d = int_or_none(c.attribute("d"));
                long long frag_duration;
                if (d && *d != 0) {
                    frag_duration = *d;
                } else {
                    long long next_time = stream_duration;
                    if (i + 1 < stream_fragments.size()) {
                        const std::string *nt = stream_fragments[i + 1]->attribute("t");
                        if (!nt) fail("Smooth Streaming fragment has no start time");
                        std::optional<long long> n = parse_python_int(*nt);
                        if (!n) fail("Smooth Streaming fragment start time is not an integer");
                        next_time = *n;
                    }
                    if (repeat == 0) fail("Smooth Streaming fragment repeat is zero");
                    frag_duration = floordiv(next_time - time, repeat);
                }
                if (repeat < 0) repeat = 0; /* range() of a negative count is empty. */
                if (static_cast<unsigned long long>(repeat) > kMaxFragments - fragments->size()) {
                    fail("Smooth Streaming manifest has too many fragments");
                }
                for (long long k = 0; k < repeat; ++k) {
                    fragments->push_back({replace_all(track_url_pattern, kStartTime, std::to_string(time)), false,
                                          static_cast<double>(frag_duration) / static_cast<double>(stream_timescale)});
                    time += frag_duration;
                }
            }

            auto params = std::make_shared<IsmParams>();
            params->stream_type = stream_type;
            params->duration = stream_duration;
            params->timescale = stream_timescale;
            params->fourcc = *fourcc;
            params->language = stream_language;
            if (const std::string *cpd = track->attribute("CodecPrivateData")) params->codec_private_data = *cpd;

            ManifestFormat mf;
            Value &f = mf.fields;
            mf.fragments = fragments;
            if (stream_type == "text") {
                f.set("ext", Value::string("ismt"));
                f.set("protocol", Value::string("ism"));
                f.set("url", Value::string(ism_url));
                f.set("manifest_url", Value::string(ism_url));
                mf.ism = params;
                result.subtitles.emplace_back(stream_language, std::move(mf));
                continue;
            }
            params->width = width.value_or(0);
            params->height = height.value_or(0);
            params->sampling_rate = sampling_rate.value_or(0);
            const std::string *channels_attr = track->attribute("Channels");
            params->channels = channels_attr ? parse_python_int(*channels_attr).value_or(0) : 2;
            const std::string *bits_attr = track->attribute("BitsPerSample");
            params->bits_per_sample = bits_attr ? parse_python_int(*bits_attr).value_or(0) : 16;
            const std::string *nal_attr = track->attribute("NALUnitLengthField");
            params->nal_unit_length_field = nal_attr ? parse_python_int(*nal_attr).value_or(0) : 4;
            mf.ism = params;

            f.set("format_id", Value::string(join_nonempty({options.id, stream_name, int_string(tbr)})));
            f.set("url", Value::string(ism_url));
            f.set("manifest_url", Value::string(ism_url));
            f.set("ext", Value::string(stream_type == "video" ? "ismv" : "isma"));
            f.set("width", opt_integer(width));
            f.set("height", opt_integer(height));
            f.set("tbr", Value::integer(tbr));
            f.set("asr", opt_integer(sampling_rate));
            f.set("vcodec", Value::string(stream_type == "audio" ? "none" : *fourcc));
            f.set("acodec", Value::string(stream_type == "video" ? "none" : *fourcc));
            f.set("protocol", Value::string("ism"));
            f.set("has_drm", Value::boolean(has_drm));
            f.set("language", Value::string(stream_language));
            f.set("audio_channels", opt_integer(int_or_none(channels_attr)));
            result.formats.push_back(std::move(mf));
        }
    }
    return result;
}

std::string utf8_ignore(std::string_view b) {
    std::string out;
    out.reserve(b.size());
    std::size_t i = 0;
    while (i < b.size()) {
        unsigned char c = static_cast<unsigned char>(b[i]);
        std::size_t len = c < 0x80 ? 1 : (c >= 0xC2 && c <= 0xDF) ? 2 : (c >= 0xE0 && c <= 0xEF) ? 3 : (c >= 0xF0 && c <= 0xF4) ? 4 : 0;
        bool ok = len != 0 && i + len <= b.size();
        for (std::size_t k = 1; ok && k < len; ++k) {
            unsigned char d = static_cast<unsigned char>(b[i + k]);
            unsigned char lo = 0x80, hi = 0xBF;
            if (k == 1 && c == 0xE0) lo = 0xA0;
            if (k == 1 && c == 0xED) hi = 0x9F;
            if (k == 1 && c == 0xF0) lo = 0x90;
            if (k == 1 && c == 0xF4) hi = 0x8F;
            ok = d >= lo && d <= hi;
        }
        if (!ok) {
            /* Python drops the longest invalid prefix: here, one byte at a time, then any stray continuation bytes. */
            ++i;
            continue;
        }
        out.append(b.substr(i, len));
        i += len;
    }
    return out;
}

namespace {

bool is_ad_fragment_start(std::string_view s) {
    return (starts_with(s, "#ANVATO-SEGMENT-INFO") && s.find("type=ad") != std::string_view::npos) ||
           (starts_with(s, "#UPLYNK-SEGMENT") && s.size() >= 3 && s.substr(s.size() - 3) == ",ad");
}

bool is_ad_fragment_end(std::string_view s) {
    return (starts_with(s, "#ANVATO-SEGMENT-INFO") && s.find("type=master") != std::string_view::npos) ||
           (starts_with(s, "#UPLYNK-SEGMENT") && s.size() >= 8 && s.substr(s.size() - 8) == ",segment");
}

long long python_int(std::string_view s) {
    std::optional<long long> v = parse_python_int(std::string(s));
    if (!v) throw std::runtime_error("invalid literal for int(): '" + std::string(s) + "'");
    return *v;
}

std::string unhexlify(std::string_view hex) {
    if (hex.size() % 2) throw std::runtime_error("Odd-length string");
    std::string out;
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        int v = 0;
        for (int k = 0; k < 2; ++k) {
            char c = hex[i + k];
            int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) throw std::runtime_error("Non-hexadecimal digit found");
            v = v * 16 + d;
        }
        out += static_cast<char>(v);
    }
    return out;
}

/* #EXT-X-KEY:METHOD=(?!NONE|AES-128) */
bool has_unsupported_key(std::string_view doc) {
    std::string_view tag = "#EXT-X-KEY:METHOD=";
    std::size_t p = 0;
    while ((p = doc.find(tag, p)) != std::string_view::npos) {
        std::string_view rest = doc.substr(p + tag.size());
        if (!starts_with(rest, "NONE") && !starts_with(rest, "AES-128")) return true;
        p += tag.size();
    }
    return false;
}

std::pair<long long, long long> byte_range_of(std::string_view spec, long long default_start) {
    /* splitted = spec.split('@'); start = int(splitted[1]) if len == 2 else default */
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    for (;;) {
        std::size_t at = spec.find('@', start);
        parts.push_back(spec.substr(start, at == std::string_view::npos ? std::string_view::npos : at - start));
        if (at == std::string_view::npos) break;
        start = at + 1;
    }
    long long sub_start = parts.size() == 2 ? python_int(parts[1]) : default_start;
    return {sub_start, sub_start + python_int(parts[0])};
}

}  // namespace

HlsMediaPlaylist parse_hls_media_playlist(std::string_view doc, const std::string &man_url, std::optional<long long> format_index,
                                          long long skip) {
    HlsMediaPlaylist out;
    out.has_drm = hls_has_drm(doc);
    out.can_download = !has_unsupported_key(doc) && !out.has_drm;
    std::vector<std::string_view> lines = split_lines(doc);

    bool ad_next = false;
    for (std::string_view raw : lines) {
        std::string_view line = strip(raw);
        if (line.empty()) continue;
        if (line[0] == '#') {
            if (is_ad_fragment_start(line)) ad_next = true;
            else if (is_ad_fragment_end(line)) ad_next = false;
            if (starts_with(line, "#EXT-X-ENDLIST")) out.ended = true;
            if (starts_with(line, "#EXT-X-TARGETDURATION:")) {
                if (std::optional<double> d = parse_python_float(std::string(line.substr(22)))) out.target_duration = *d;
            }
            continue;
        }
        if (ad_next) ++out.ad_frags;
        else ++out.media_frags;
    }

    long long media_sequence = 0;
    struct Key {
        std::string method = "NONE";
        std::string uri;
        bool has_uri = false;
        std::optional<std::string> iv;
    } key;
    std::optional<std::pair<long long, long long>> byte_range;
    long long byte_range_offset = 0;
    long long discontinuity_count = 0;
    long long frag_index = 0;
    ad_next = false;
    auto add = [&](std::string url, std::optional<std::pair<long long, long long>> range, bool init) {
        HlsFragment f;
        f.frag_index = frag_index;
        f.url = std::move(url);
        f.byte_range = range;
        f.method = key.method;
        f.key_uri = key.uri;
        f.iv = key.iv;
        f.media_sequence = media_sequence;
        f.is_init = init;
        out.fragments.push_back(std::move(f));
    };
    for (std::string_view raw : lines) {
        std::string_view line = strip(raw);
        if (line.empty()) continue;
        if (line[0] != '#') {
            if (format_index && discontinuity_count != *format_index) continue;
            if (ad_next) continue;
            ++frag_index;
            if (out.fragments.size() >= kMaxFragments) throw std::runtime_error("the playlist has too many segments");
            add(url_join(man_url, line), byte_range, false);
            ++media_sequence;
            if (byte_range) {
                byte_range_offset = byte_range->second;
                byte_range.reset();
            }
        } else if (starts_with(line, "#EXT-X-MAP")) {
            if (format_index && discontinuity_count != *format_index) continue;
            if (frag_index > 0) throw std::runtime_error("Initialization fragment found after media fragments, unable to download");
            ++frag_index;
            std::optional<std::string> uri, range;
            for (const auto &attr : parse_m3u8_attributes(line.size() > 11 ? line.substr(11) : std::string_view())) {
                if (attr.first == "URI") uri = attr.second;
                else if (attr.first == "BYTERANGE") range = attr.second;
            }
            if (!uri || uri->empty()) throw std::runtime_error("the initialization fragment has no URI");
            std::optional<std::pair<long long, long long>> map_range;
            if (range && !range->empty()) map_range = byte_range_of(*range, 0);
            add(url_join(man_url, *uri), map_range, true);
            ++media_sequence;
        } else if (starts_with(line, "#EXT-X-KEY")) {
            std::string previous_uri = key.uri;
            Key next;
            bool has_method = false;
            std::optional<std::string> iv_hex;
            for (const auto &attr : parse_m3u8_attributes(line.size() > 11 ? line.substr(11) : std::string_view())) {
                if (attr.first == "METHOD") {
                    next.method = attr.second;
                    has_method = true;
                } else if (attr.first == "URI") {
                    next.uri = attr.second;
                    next.has_uri = true;
                } else if (attr.first == "IV") {
                    iv_hex = attr.second;
                }
            }
            if (!has_method) throw std::runtime_error("KeyError: 'METHOD'");
            if (next.method == "AES-128") {
                if (iv_hex) {
                    std::string hex = iv_hex->size() > 2 ? iv_hex->substr(2) : std::string();
                    if (hex.size() < 32) hex.insert(0, 32 - hex.size(), '0');
                    next.iv = unhexlify(hex);
                }
                if (!next.has_uri) throw std::runtime_error("KeyError: 'URI'");
                next.uri = url_join(man_url, next.uri);
            } else {
                /* Other methods keep their attributes; only AES-128 is decrypted. */
                next.uri.clear();
            }
            (void)previous_uri;
            key = std::move(next);
        } else if (starts_with(line, "#EXT-X-MEDIA-SEQUENCE")) {
            media_sequence = python_int(line.size() > 22 ? line.substr(22) : std::string_view());
        } else if (starts_with(line, "#EXT-X-BYTERANGE")) {
            byte_range = byte_range_of(line.size() > 17 ? line.substr(17) : std::string_view(), byte_range_offset);
        } else if (is_ad_fragment_start(line)) {
            ad_next = true;
        } else if (is_ad_fragment_end(line)) {
            ad_next = false;
        } else if (starts_with(line, "#EXT-X-DISCONTINUITY")) {
            ++discontinuity_count;
        }
    }
    /*
     * Resuming drops the segments already written. yt-dlp skips them inside
     * the loop, so its media sequence and byte offsets stop counting there;
     * mmrl filters afterwards so both stay right. The init segment is always
     * kept, as in yt-dlp.
     */
    if (skip > 0) {
        std::vector<HlsFragment> kept;
        for (HlsFragment &f : out.fragments)
            if (f.is_init || f.frag_index > skip) kept.push_back(std::move(f));
        out.fragments = std::move(kept);
    }
    return out;
}

}  // namespace mmrl
