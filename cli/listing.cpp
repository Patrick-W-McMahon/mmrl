#include "listing.hpp"
#include "outtmpl.hpp"
#include "run.hpp"
#include "style.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>

namespace mmrl::cli {

namespace {

const Value *get(const Value &obj, const char *key) {
    const Value *v = obj.is_object() ? obj.find(key) : nullptr;
    return v && !v->is_null() ? v : nullptr;
}

bool truthy(const Value *v) {
    if (!v) return false;
    switch (v->type()) {
        case Value::Type::Null: return false;
        case Value::Type::Bool: return v->as_bool();
        case Value::Type::Int: return v->as_int() != 0;
        case Value::Type::Double: return v->as_double() != 0;
        case Value::Type::String: return !v->as_string().empty();
        case Value::Type::Array: return !v->items().empty();
        case Value::Type::Object: return !v->members().empty();
    }
    return false;
}

std::string text_of(const Value *v) { return v ? python_str(*v) : std::string("None"); }

/* Python's round(): integers stay, floats round half to even. */
long long py_round(const Value &v) {
    if (v.is_int()) return v.as_int();
    return static_cast<long long>(std::nearbyint(v.as_double()));
}

/* Python's "%Nd" of a number, which truncates a float. */
std::string pct_d(const Value &v, int width = 0) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%*lld", width, static_cast<long long>(v.as_int()));
    return buf;
}

std::string format_decimal_suffix(double num) {
    static const char *const suffixes[] = {"", "k", "M", "G", "T", "P", "E", "Z", "Y"};
    if (num < 0 || std::isnan(num)) return "None";
    long exponent = num == 0 ? 0 : std::min(static_cast<long>(std::trunc(std::log(num) / std::log(1000.0))), 8L);
    long index = exponent < 0 ? 9 + exponent : exponent;
    char buf[64];
    std::snprintf(buf, sizeof buf, "%lld%s", static_cast<long long>(num / std::pow(1000.0, static_cast<double>(exponent))),
                  suffixes[std::clamp(index, 0L, 8L)]);
    return buf;
}

/* yt-dlp's shorten_protocol_name. */
std::string short_protocol(const std::string &proto) {
    if (proto == "m3u8_native") return "m3u8";
    if (proto == "m3u8") return "m3u8F";
    if (proto == "rtmp_ffmpeg") return "rtmpF";
    if (proto == "http_dash_segments") return "dash";
    if (proto == "http_dash_segments_generator") return "dashG";
    if (proto == "websocket_frag") return "WSfrag";
    return proto;
}

std::size_t width_of(const std::string &text) {
    /* yt-dlp measures cells without their color codes. */
    const std::string s = remove_terminal_sequences(text);
    std::size_t n = 0;
    for (unsigned char c : s) {
        if (c == '\t') continue;
        if ((c & 0xC0) != 0x80) ++n; /* Count code points, as Python's len does. */
    }
    return n;
}

std::string join_nonempty(const std::vector<std::string> &parts, const std::string &delim) {
    std::string out;
    for (const std::string &p : parts) {
        if (p.empty()) continue;
        if (!out.empty()) out += delim;
        out += p;
    }
    return out;
}

std::string replace_all(std::string s, const std::string &from, const std::string &to) {
    for (std::size_t pos = 0; (pos = s.find(from, pos)) != std::string::npos; pos += to.size()) s.replace(pos, from.size(), to);
    return s;
}

std::string simplified_codec(const Value &f, const char *field, const TextStyle &style) {
    const Value *codec = get(f, field);
    if (!truthy(codec)) return "unknown";
    const std::string c = text_of(codec);
    if (c != "none") {
        std::string out;
        std::size_t start = 0;
        for (int part = 0; part < 4; ++part) {
            std::size_t dot = c.find('.', start);
            if (part) out += '.';
            out += c.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
            if (dot == std::string::npos) break;
            start = dot + 1;
        }
        return out;
    }
    const Value *acodec = get(f, "acodec");
    const Value *vcodec = get(f, "vcodec");
    if (std::string(field) == "vcodec" && acodec && text_of(acodec) == "none") return "images";
    if (std::string(field) == "acodec" && vcodec && text_of(vcodec) == "none") return "";
    return style(std::string(field) == "vcodec" ? "audio only" : "video only", styles::suppress);
}

/* yt-dlp's _format_note, for --list-formats-old. */
std::string format_note(const Value &f) {
    std::string res;
    auto comma = [&](const char *sep) {
        if (!res.empty()) res += sep;
    };
    const Value *ext = get(f, "ext");
    if (ext && (text_of(ext) == "f4f" || text_of(ext) == "f4m")) res += "(unsupported)";
    if (const Value *lang = get(f, "language"); truthy(lang)) {
        comma(" ");
        res += "[" + text_of(lang) + "]";
    }
    if (const Value *note = get(f, "format_note")) {
        comma(" ");
        res += text_of(note);
    }
    if (const Value *tbr = get(f, "tbr")) {
        comma(", ");
        res += pct_d(*tbr, 4) + "k";
    }
    if (const Value *container = get(f, "container")) {
        comma(", ");
        res += text_of(container) + " container";
    }
    const Value *vcodec = get(f, "vcodec"), *vbr = get(f, "vbr"), *abr = get(f, "abr");
    if (vcodec && text_of(vcodec) != "none") {
        comma(", ");
        res += text_of(vcodec);
        if (vbr) res += "@";
    } else if (vbr && abr) {
        res += "video@";
    }
    if (vbr) res += pct_d(*vbr, 4) + "k";
    if (const Value *fps = get(f, "fps")) {
        comma(", ");
        res += text_of(fps) + "fps";
    }
    if (const Value *acodec = get(f, "acodec")) {
        comma(", ");
        if (text_of(acodec) == "none") {
            res += "video only";
        } else {
            std::string a = text_of(acodec);
            while (width_of(a) < 5) a += ' ';
            res += a;
        }
    } else if (abr) {
        comma(", ");
        res += "audio";
    }
    if (abr) res += "@" + pct_d(*abr, 3) + "k";
    if (const Value *asr = get(f, "asr")) res += " (" + pct_d(*asr, 5) + "Hz)";
    if (const Value *size = get(f, "filesize")) {
        comma(", ");
        res += format_bytes(size->as_double());
    } else if (const Value *approx = get(f, "filesize_approx")) {
        comma(", ");
        res += "~" + format_bytes(approx->as_double());
    }
    return res;
}

std::vector<const Value *> formats_of(const Value &info) {
    std::vector<const Value *> out;
    const Value *formats = get(info, "formats");
    if (!formats) {
        const Value *type = get(info, "_type");
        if (get(info, "url") && (!type || text_of(type) == "video")) out.push_back(&info);
        return out;
    }
    if (formats->is_array())
        for (const Value &f : formats->items()) out.push_back(&f);
    return out;
}

} // namespace

std::string format_resolution(const Value &f, const std::string &fallback) {
    const Value *vcodec = get(f, "vcodec"), *acodec = get(f, "acodec");
    if (vcodec && text_of(vcodec) == "none" && !(acodec && text_of(acodec) == "none")) return "audio only";
    if (const Value *res = get(f, "resolution")) return text_of(res);
    const Value *w = get(f, "width"), *h = get(f, "height");
    if (truthy(w) && truthy(h)) return pct_d(*w) + "x" + pct_d(*h);
    if (truthy(h)) return text_of(h) + "p";
    if (truthy(w)) return pct_d(*w) + "x?";
    return fallback;
}

std::string render_table(const std::vector<std::string> &header_in, const std::vector<std::vector<std::string>> &data_in,
                         const std::string &delim, int extra_gap, bool hide_empty) {
    std::vector<std::string> header = header_in;
    std::vector<std::vector<std::string>> data = data_in;
    if (hide_empty && !data.empty()) {
        const std::size_t cols = data.front().size();
        std::vector<bool> keep(cols, false);
        for (const auto &row : data)
            for (std::size_t i = 0; i < cols && i < row.size(); ++i)
                if (width_of(row[i])) keep[i] = true;
        auto filter = [&](const std::vector<std::string> &row) {
            std::vector<std::string> out;
            for (std::size_t i = 0; i < row.size(); ++i)
                if (i >= keep.size() || keep[i]) out.push_back(row[i]);
            return out;
        };
        header = filter(header);
        for (auto &row : data) row = filter(row);
    }
    std::vector<std::vector<std::string>> table;
    table.push_back(header);
    for (auto &row : data) table.push_back(row);
    std::vector<std::size_t> max_lens(header.size(), 0);
    for (const auto &row : table)
        for (std::size_t i = 0; i < row.size() && i < max_lens.size(); ++i) max_lens[i] = std::max(max_lens[i], width_of(row[i]));
    extra_gap += 1;
    if (!delim.empty()) {
        std::vector<std::string> line;
        for (std::size_t ml : max_lens) {
            std::string cell;
            for (std::size_t k = 0; k < ml + extra_gap; ++k) cell += delim;
            line.push_back(cell);
        }
        if (!line.empty()) line.back().resize(line.back().size() - extra_gap * delim.size());
        table.insert(table.begin() + 1, line);
    }
    std::string out;
    for (std::size_t r = 0; r < table.size(); ++r) {
        std::string line;
        for (std::size_t i = 0; i < table[r].size(); ++i) {
            const std::string &text = table[r][i];
            /* Python's " " * n is empty for a negative n, as in the delimiter row. */
            const long pad = static_cast<long>(max_lens[i]) - static_cast<long>(width_of(text));
            if (text.find('\t') != std::string::npos) {
                line += replace_all(text, "\t", std::string(static_cast<std::size_t>(std::max(0L, pad)), ' ')) + std::string(extra_gap, ' ');
            } else {
                line += text + std::string(static_cast<std::size_t>(std::max(0L, pad + extra_gap)), ' ');
            }
        }
        while (!line.empty() && line.back() == ' ') line.pop_back();
        if (r) out += '\n';
        out += line;
    }
    return out;
}

static std::vector<std::string> list_headers(const std::vector<std::string> &headers, const ListStyle &style) {
    if (!style.table) return headers;
    std::vector<std::string> out;
    for (const std::string &h : headers) out.push_back(style.out(h, styles::headers));
    return out;
}

std::optional<std::string> render_formats_table(const Value &info, const ListStyle &style) {
    const bool table = style.table;
    const TextStyle &out = style.out;
    const std::vector<const Value *> formats = formats_of(info);
    if (formats.empty()) return std::nullopt;
    std::vector<std::vector<std::string>> rows;
    auto field = [](const Value &f, const char *key) {
        const Value *v = get(f, key);
        return truthy(v) ? text_of(v) : std::string();
    };
    if (!table) {
        for (const Value *f : formats) {
            const Value *pref = get(*f, "preference");
            if (pref && pref->as_double() < -1000) continue;
            rows.push_back({field(*f, "format_id"), field(*f, "ext"), format_resolution(*f), format_note(*f)});
        }
        return render_table({"format code", "extension", "resolution", "note"}, rows, "", 1);
    }
    const std::string delim = out("\xE2\x94\x82", styles::delim, "|", true); /* │ */
    const Value *duration = get(info, "duration");
    for (const Value *fp : formats) {
        const Value &f = *fp;
        const Value *pref = get(f, "preference");
        if (pref && pref->as_double() < -1000) continue;
        auto right_round = [&](const char *key, const char *suffix) {
            const Value *v = get(f, key);
            return truthy(v) ? "\t" + std::to_string(py_round(*v)) + suffix : std::string();
        };
        std::string size;
        if (const Value *s = get(f, "filesize"); truthy(s)) {
            size = " \t" + format_bytes(s->as_double());
        } else if (const Value *a = get(f, "filesize_approx"); truthy(a)) {
            size = "\xE2\x89\x88\t" + format_bytes(a->as_double()); /* ≈ */
        } else if (const Value *tbr = get(f, "tbr"); tbr && duration) {
            double bytes = std::trunc(duration->as_double() * tbr->as_double() * (1000.0 / 8));
            if (bytes != 0) size = out("~\t" + format_bytes(bytes), styles::suppress);
        }
        std::string range;
        if (const Value *dr = get(f, "dynamic_range"); dr && text_of(dr) != "SDR") range = replace_all(text_of(dr), "HDR", "");
        const Value *ch = get(f, "audio_channels");
        const Value *asr = get(f, "asr");
        const Value *drm = get(f, "has_drm");
        std::string drm_text;
        if (drm && drm->is_string() && drm->as_string() == "maybe") drm_text = out("Maybe DRM", styles::warning);
        else if (truthy(drm)) drm_text = out("DRM", styles::bad_format);
        const std::string ext = field(f, "ext");
        std::string container;
        if (const Value *c = get(f, "container"); c && !(get(f, "ext") && text_of(c) == text_of(get(f, "ext")))) container = text_of(c);
        const std::string lang = field(f, "language");
        rows.push_back({
            out(field(f, "format_id"), styles::id),
            ext,
            format_resolution(f),
            right_round("fps", ""),
            range,
            truthy(ch) ? "\t" + text_of(ch) : std::string(),
            delim,
            size,
            right_round("tbr", "k"),
            short_protocol(field(f, "protocol")),
            delim,
            simplified_codec(f, "vcodec", out),
            right_round("vbr", "k"),
            simplified_codec(f, "acodec", out),
            right_round("abr", "k"),
            truthy(asr) ? "\t" + format_decimal_suffix(asr->as_double()) : std::string(),
            join_nonempty({lang.empty() ? "" : "[" + lang + "]",
                           join_nonempty({ext == "f4f" || ext == "f4m" ? out("UNSUPPORTED", styles::bad_format) : "", drm_text,
                                          truthy(get(f, "__needs_testing")) ? out("Untested", styles::warning) : "",
                                          field(f, "format_note"), container},
                                         ", ")},
                          " "),
        });
    }
    return render_table(list_headers({"ID", "EXT", "RESOLUTION", "\tFPS", "HDR", "CH", delim, "\tFILESIZE", "\tTBR", "PROTO", delim,
                                      "VCODEC", "\tVBR", "ACODEC", "\tABR", "\tASR", "MORE INFO"},
                                     style),
                        rows, out("\xE2\x94\x80", styles::delim, "-", true), 0, true); /* ─ */
}

std::optional<std::string> render_thumbnails_table(const Value &info, const ListStyle &style) {
    const Value *thumbs = get(info, "thumbnails");
    if (!thumbs || !thumbs->is_array() || thumbs->items().empty()) return std::nullopt;
    std::vector<std::vector<std::string>> rows;
    for (const Value &t : thumbs->items()) {
        const Value *w = get(t, "width"), *h = get(t, "height");
        rows.push_back({text_of(get(t, "id")), truthy(w) ? text_of(w) : "unknown", truthy(h) ? text_of(h) : "unknown",
                        text_of(get(t, "url"))});
    }
    return render_table(list_headers({"ID", "Width", "Height", "URL"}, style), rows);
}

std::optional<std::string> render_subtitles_table(const Value *subtitles, const ListStyle &style) {
    if (!truthy(subtitles) || !subtitles->is_object()) return std::nullopt;
    std::vector<std::vector<std::string>> rows;
    for (const auto &[lang, tracks] : subtitles->members()) {
        std::vector<std::string> exts, names;
        if (tracks.is_array()) {
            for (auto it = tracks.items().rbegin(); it != tracks.items().rend(); ++it) {
                exts.push_back(text_of(get(*it, "ext")));
                const Value *name = get(*it, "name");
                names.push_back(truthy(name) ? text_of(name) : "unknown");
            }
        }
        if (!names.empty() && std::set<std::string>(names.begin(), names.end()).size() == 1)
            names = names.front() == "unknown" ? std::vector<std::string>{} : std::vector<std::string>{names.front()};
        auto join = [](const std::vector<std::string> &v) {
            std::string out;
            for (std::size_t i = 0; i < v.size(); ++i) out += (i ? ", " : "") + v[i];
            return out;
        };
        rows.push_back({lang, join(names), join(exts)});
    }
    return render_table(list_headers({"Language", "Name", "Formats"}, style), rows, "", 0, true);
}

} // namespace mmrl::cli
