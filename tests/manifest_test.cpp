/*
 * HLS, DASH and Smooth Streaming manifest tests. The cases in
 * tests/fixtures/manifest_vectors.json were written by yt-dlp itself
 * (tests/tools/gen_manifest_vectors.py), so MMRL must give the same formats.
 */
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "internal.hpp"
#include "aes.hpp"
#include "manifest.hpp"
#include "piff.hpp"

using mmrl::Value;

namespace {

int failures = 0;
int checked = 0;

void fail(const std::string &what, const std::string &input, const std::string &expected, const std::string &got) {
    ++failures;
    if (failures <= 40) {
        std::string shown = input.size() > 1500 ? input.substr(0, 1500) + "..." : input;
        std::fprintf(stderr, "%s mismatch for:\n%s\n  expected: %s\n  got:      %s\n", what.c_str(), shown.c_str(),
                     expected.c_str(), got.c_str());
    }
}

std::string json(const Value &v) {
    std::string out;
    mmrl::write_json(v, out);
    return out;
}

const std::string &str(const Value &obj, const char *key) {
    static const std::string empty;
    const Value *v = obj.find(key);
    return v && v->is_string() ? v->as_string() : empty;
}

/* Same keys in the same order, and equal values. Numbers compare by value, so yt-dlp's 1.0 equals 1. */
bool same(const Value &a, const Value &b) {
    if (a.is_number() && b.is_number()) {
        double x = a.as_double(), y = b.as_double();
        return x == y || (std::fabs(x - y) <= 1e-9 * std::fmax(std::fabs(x), std::fabs(y)));
    }
    if (a.type() != b.type()) return false;
    switch (a.type()) {
        case Value::Type::Null: return true;
        case Value::Type::Bool: return a.as_bool() == b.as_bool();
        case Value::Type::String: return a.as_string() == b.as_string();
        case Value::Type::Array: {
            const auto &x = a.items(), &y = b.items();
            if (x.size() != y.size()) return false;
            for (std::size_t i = 0; i < x.size(); ++i) {
                if (!same(x[i], y[i])) return false;
            }
            return true;
        }
        case Value::Type::Object: {
            const auto &x = a.members(), &y = b.members();
            if (x.size() != y.size()) return false;
            for (std::size_t i = 0; i < x.size(); ++i) {
                if (x[i].first != y[i].first || !same(x[i].second, y[i].second)) return false;
            }
            return true;
        }
        default: return false;
    }
}

Value fragments_value(const mmrl::FragmentList &list) {
    Value out = Value::array();
    for (const mmrl::Fragment &f : list) {
        Value item = Value::array();
        item.push(Value::string(f.is_path ? "path" : "url"));
        item.push(Value::string(f.location));
        item.push(f.duration ? Value::number(*f.duration) : Value());
        out.push(std::move(item));
    }
    return out;
}

Value ism_value(const mmrl::IsmParams &p, const Value &expected) {
    Value out = Value::object();
    /* Only the keys yt-dlp gives for this kind of track, in its order. */
    for (const auto &m : expected.members()) {
        const std::string &k = m.first;
        if (k == "stream_type") out.set(k, Value::string(p.stream_type));
        else if (k == "duration") out.set(k, Value::integer(p.duration));
        else if (k == "timescale") out.set(k, Value::integer(p.timescale));
        else if (k == "width") out.set(k, Value::integer(p.width));
        else if (k == "height") out.set(k, Value::integer(p.height));
        else if (k == "fourcc") out.set(k, Value::string(p.fourcc));
        else if (k == "language") out.set(k, Value::string(p.language));
        else if (k == "codec_private_data") out.set(k, Value::string(p.codec_private_data));
        else if (k == "sampling_rate") out.set(k, Value::integer(p.sampling_rate));
        else if (k == "channels") out.set(k, Value::integer(p.channels));
        else if (k == "bits_per_sample") out.set(k, Value::integer(p.bits_per_sample));
        else if (k == "nal_unit_length_field") out.set(k, Value::integer(p.nal_unit_length_field));
        else out.set(k, Value::string("<missing>"));
    }
    return out;
}

Value entry_value(const mmrl::ManifestFormat &f, const Value &expected) {
    Value out = Value::object();
    out.set("fields", f.fields);
    if (f.fragments) out.set("fragments", fragments_value(*f.fragments));
    if (f.ism) {
        const Value *e = expected.find("ism");
        out.set("ism", ism_value(*f.ism, e ? *e : Value::object()));
    }
    return out;
}

Value result_value(const mmrl::ManifestResult &r, const Value &expected) {
    Value out = Value::object();
    Value formats = Value::array();
    const Value *ef = expected.find("formats");
    for (std::size_t i = 0; i < r.formats.size(); ++i) {
        const Value *e = ef && i < ef->items().size() ? &ef->items()[i] : nullptr;
        formats.push(entry_value(r.formats[i], e ? *e : Value::object()));
    }
    out.set("formats", std::move(formats));
    /* yt-dlp groups subtitles by language, in the order each language first appears. */
    std::vector<std::string> langs;
    for (const auto &s : r.subtitles) {
        if (std::find(langs.begin(), langs.end(), s.first) == langs.end()) langs.push_back(s.first);
    }
    Value subs = Value::array();
    const Value *es = expected.find("subtitles");
    std::size_t index = 0;
    for (const std::string &lang : langs) {
        for (const auto &s : r.subtitles) {
            if (s.first != lang) continue;
            const Value *e = es && index < es->items().size() ? &es->items()[index] : nullptr;
            Value pair = Value::array();
            pair.push(Value::string(lang));
            pair.push(entry_value(s.second, e && e->items().size() == 2 ? e->items()[1] : Value::object()));
            subs.push(std::move(pair));
            ++index;
        }
    }
    out.set("subtitles", std::move(subs));
    return out;
}

void check_manifests(const Value &root, const char *kind) {
    for (const Value &c : root.find(kind)->items()) {
        const std::string &doc = str(c, "doc");
        const std::string &url = str(c, "url");
        mmrl::ManifestOptions options;
        const Value &o = *c.find("options");
        if (const Value *v = o.find("id")) options.id = v->as_string();
        if (const Value *v = o.find("ext")) options.ext = v->as_string();
        if (const Value *v = o.find("preference")) options.preference = v->as_double();
        if (const Value *v = o.find("quality")) options.quality = v->as_double();
        if (const Value *v = o.find("live")) options.live = v->as_bool();
        if (const Value *v = o.find("dynamic_mpd")) options.dynamic_mpd = v->as_bool();
        if (const Value *v = o.find("split")) options.split_discontinuity = v->as_bool();
        std::vector<std::string> fetched;
        const Value *playlists = c.find("playlists");
        if (playlists) {
            options.fetch_playlist = [&](const std::string &playlist_url) {
                fetched.push_back(playlist_url);
                const Value *p = playlists->find(playlist_url);
                if (!p) throw std::runtime_error("yt-dlp did not fetch " + playlist_url);
                if (p->is_null()) throw std::runtime_error("HTTP 404");
                return p->as_string();
            };
        }
        ++checked;
        mmrl::ManifestResult r;
        try {
            if (std::string(kind) == "m3u8") r = mmrl::parse_m3u8(doc, url, options);
            else if (std::string(kind) == "mpd") r = mmrl::parse_mpd(doc, url, options);
            else r = mmrl::parse_ism(doc, url, options);
        } catch (const std::exception &e) {
            if (!c.find("error")) fail(kind, doc, "a result", std::string("error: ") + e.what());
            continue;
        }
        if (c.find("error")) {
            fail(kind, doc, "an error (" + str(c, "error") + ")", json(result_value(r, Value::object())));
            continue;
        }
        const Value &expected = *c.find("result");
        Value got = result_value(r, expected);
        if (!same(got, expected)) fail(kind, doc, json(expected), json(got));
        if (playlists && std::set<std::string>(fetched.begin(), fetched.end()).size() != playlists->members().size()) {
            fail(kind, doc, std::to_string(playlists->members().size()) + " playlists fetched", std::to_string(fetched.size()));
        }
    }
}

void check_small(const Value &root) {
    for (const Value &c : root.find("codecs")->items()) {
        const std::string &in = c.items()[0].as_string();
        Value got = mmrl::parse_codecs(in);
        ++checked;
        if (!same(got, c.items()[1])) fail("codecs", in, json(c.items()[1]), json(got));
    }
    for (const Value &c : root.find("durations")->items()) {
        const std::string &in = c.items()[0].as_string();
        const Value &expected = c.items()[1];
        std::optional<double> got = mmrl::parse_duration(in);
        ++checked;
        /* yt-dlp raises for a number like 1.2.3; MMRL gives no duration. */
        if (expected.is_string()) {
            if (got) fail("duration", in, "none", mmrl::python_float(*got));
        } else if (expected.is_null() != !got || (got && !same(Value::number(*got), expected))) {
            fail("duration", in, json(expected), got ? mmrl::python_float(*got) : "none");
        }
    }
    for (const Value &c : root.find("attributes")->items()) {
        const std::string &in = c.items()[0].as_string();
        /* A dict: a repeated key keeps its first place and its last value. */
        Value got = Value::array();
        std::vector<std::string> keys;
        std::vector<std::string> values;
        for (const auto &kv : mmrl::parse_m3u8_attributes(in)) {
            std::string v = kv.second;
            auto it = std::find(keys.begin(), keys.end(), kv.first);
            if (it == keys.end()) {
                keys.push_back(kv.first);
                values.push_back(v);
            } else {
                values[static_cast<std::size_t>(it - keys.begin())] = v;
            }
        }
        for (std::size_t i = 0; i < keys.size(); ++i) {
            Value pair = Value::array();
            pair.push(Value::string(keys[i]));
            pair.push(Value::string(values[i]));
            got.push(std::move(pair));
        }
        ++checked;
        if (!same(got, c.items()[1])) fail("attributes", in, json(c.items()[1]), json(got));
    }
    for (const Value &c : root.find("drm")->items()) {
        const std::string &in = c.items()[0].as_string();
        bool got = mmrl::hls_has_drm(in);
        ++checked;
        if (got != c.items()[1].as_bool()) fail("drm", in, c.items()[1].as_bool() ? "true" : "false", got ? "true" : "false");
    }
}

std::string hex(const std::string &bytes) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (unsigned char c : bytes) {
        out += digits[c >> 4];
        out += digits[c & 15];
    }
    return out;
}

std::string unhex(const std::string &h) {
    std::string out;
    for (std::size_t i = 0; i + 1 < h.size(); i += 2) out += static_cast<char>(std::stoi(h.substr(i, 2), nullptr, 16));
    return out;
}

/* The fragment list yt-dlp's HlsFD built, field by field. */
void check_hls_media(const Value &root) {
    for (const Value &c : root.find("hls_media")->items()) {
        const std::string &doc = str(c, "doc");
        std::optional<long long> format_index;
        if (const Value *fi = c.find("format_index"); fi && fi->is_number()) format_index = static_cast<long long>(fi->as_double());
        long long skip = static_cast<long long>(c.find("skip")->as_double());
        ++checked;
        mmrl::HlsMediaPlaylist got;
        bool threw = false;
        std::string error;
        try {
            got = mmrl::parse_hls_media_playlist(doc, str(c, "url"), format_index, skip);
        } catch (const std::exception &e) {
            threw = true;
            error = e.what();
        }
        bool can = c.find("can_download")->as_bool();
        if (!threw && got.has_drm != c.find("has_drm")->as_bool()) fail("hls has_drm", doc, "", "");
        if (!threw && got.can_download != can) fail("hls can_download", doc, can ? "true" : "false", "");
        if (!can) continue; /* yt-dlp stops before reading the segments. */
        if (c.find("raises")) {
            if (!threw) fail("hls media", doc, "an error", "no error");
            continue;
        }
        if (threw) {
            fail("hls media", doc, "fragments", error);
            continue;
        }
        if (got.media_frags != static_cast<long long>(c.find("media_frags")->as_double()) ||
            got.ad_frags != static_cast<long long>(c.find("ad_frags")->as_double()))
            fail("hls counts", doc, json(*c.find("media_frags")), std::to_string(got.media_frags));
        Value list = Value::array();
        for (const mmrl::HlsFragment &f : got.fragments) {
            Value item = Value::object();
            item.set("frag_index", Value::number(static_cast<double>(f.frag_index)));
            item.set("url", Value::string(f.url));
            /* yt-dlp stops counting the media sequence and byte offsets at skipped segments; MMRL doesn't, so a resume decrypts right. */
            if (skip == 0) {
                item.set("media_sequence", Value::number(static_cast<double>(f.media_sequence)));
                item.set("method", Value::string(f.method));
                if (f.byte_range) {
                    Value r = Value::array();
                    r.push(Value::number(static_cast<double>(f.byte_range->first)));
                    r.push(Value::number(static_cast<double>(f.byte_range->second)));
                    item.set("byte_range", std::move(r));
                }
                if (f.method == "AES-128") {
                    item.set("key_uri", Value::string(f.key_uri));
                    if (f.iv) item.set("iv", Value::string(hex(*f.iv)));
                }
            }
            list.push(std::move(item));
        }
        Value expected = Value::array();
        for (const Value &f : c.find("fragments")->items()) {
            Value item = skip == 0 ? f : Value::object();
            if (skip != 0) item.set("frag_index", *f.find("frag_index"));
            /* yt-dlp leaves a //host/path segment as it is and later fetches it over http; MMRL uses the playlist's scheme. */
            std::string url = str(f, "url");
            if (url.rfind("//", 0) == 0) url = "https:" + url;
            item.set("url", Value::string(url));
            expected.push(std::move(item));
        }
        if (!same(list, expected)) fail("hls fragments", doc, json(expected), json(list));
    }
}

void check_piff(const Value &root) {
    for (const Value &c : root.find("piff")->items()) {
        const Value &p = *c.find("params");
        mmrl::IsmParams params;
        auto num = [&](const char *key, long long &out) {
            if (const Value *v = p.find(key); v && v->is_number()) out = static_cast<long long>(v->as_double());
        };
        params.stream_type = str(p, "stream_type");
        params.fourcc = str(p, "fourcc");
        if (p.find("language")) params.language = str(p, "language");
        params.codec_private_data = str(p, "codec_private_data");
        num("duration", params.duration);
        num("timescale", params.timescale);
        num("width", params.width);
        num("height", params.height);
        num("sampling_rate", params.sampling_rate);
        num("channels", params.channels);
        num("bits_per_sample", params.bits_per_sample);
        num("nal_unit_length_field", params.nal_unit_length_field);
        long long track = 0;
        num("track_id", track);
        auto when = static_cast<std::uint64_t>(c.find("time")->as_double());
        ++checked;
        std::string got;
        bool threw = false;
        try {
            got = mmrl::piff_header(params, static_cast<std::uint32_t>(track), when);
        } catch (const std::exception &e) {
            threw = true;
            got = e.what();
        }
        if (c.find("raises")) {
            if (!threw) fail("piff", json(p), "an error", hex(got));
            continue;
        }
        if (threw || hex(got) != str(c, "hex")) fail("piff", json(p), str(c, "hex"), threw ? got : hex(got));
        /* The track id comes back out of a fragment built around it. */
        if (!threw) {
            std::string tfhd = std::string("\0\0\0\x10tfhd\0\0\0\0", 12) + got.substr(0, 0);
            tfhd += static_cast<char>((track >> 24) & 255);
            tfhd += static_cast<char>((track >> 16) & 255);
            tfhd += static_cast<char>((track >> 8) & 255);
            tfhd += static_cast<char>(track & 255);
            std::string traf = std::string("\0\0\0\x18traf", 8) + tfhd;
            std::string moof = std::string("\0\0\0\x08mfhd", 8) + std::string("\0\0\0\x20moof", 8) + traf;
            std::optional<std::uint32_t> id = mmrl::ism_track_id(moof);
            ++checked;
            if (!id || *id != static_cast<std::uint32_t>(track)) fail("ism track id", json(p), std::to_string(track), id ? std::to_string(*id) : "none");
        }
    }
    ++checked;
    if (mmrl::ism_track_id(std::string("\0\0\0\x04moof", 8))) fail("ism track id", "a broken box", "none", "an id");
}

/* FIPS-197 appendix C and NIST SP 800-38A F.2 (CBC). */
void check_aes() {
    struct Block {
        const char *key, *plain, *cipher;
    } blocks[] = {
        {"000102030405060708090a0b0c0d0e0f", "00112233445566778899aabbccddeeff", "69c4e0d86a7b0430d8cdb78070b4c55a"},
        {"000102030405060708090a0b0c0d0e0f1011121314151617", "00112233445566778899aabbccddeeff", "dda97ca4864cdfe06eaf70a0ec0d7191"},
        {"000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", "00112233445566778899aabbccddeeff",
         "8ea2b7ca516745bfeafc49904b496089"},
    };
    for (const Block &b : blocks) {
        ++checked;
        std::string in = unhex(b.plain);
        std::uint8_t out[16];
        mmrl::aes_encrypt_block(reinterpret_cast<const std::uint8_t *>(in.data()), out, unhex(b.key));
        std::string got = hex(std::string(reinterpret_cast<const char *>(out), 16));
        if (got != b.cipher) fail("aes block", b.key, b.cipher, got);
        ++checked;
        std::string back = hex(mmrl::aes_cbc_decrypt(unhex(b.cipher), unhex(b.key), std::string(16, '\0')));
        if (back != b.plain) fail("aes block decrypt", b.key, b.plain, back);
    }
    const std::string plain =
        "6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e5130c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710";
    struct Cbc {
        const char *key, *cipher;
    } cbcs[] = {
        {"2b7e151628aed2a6abf7158809cf4f3c",
         "7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b273bed6b8e3c1743b7116e69e222295163ff1caa1681fac09120eca307586e1a7"},
        {"8e73b0f7da0e6452c810f32b809079e562f8ead2522c6b7b",
         "4f021db243bc633d7178183a9fa071e8b4d9ada9ad7dedf4e5e738763f69145a571b242012fb7ae07fa9baac3df102e008b0e27988598881d920a9e64f5615cd"},
        {"603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4",
         "f58c4c04d6e5f1ba779eabfb5f7bfbd69cfc4e967edb808d679f777bc6702c7d39f23369a9d9bacfa530e26304231461b2eb05e2c39be9fcda6c19078c6a9d1b"},
    };
    for (const Cbc &c : cbcs) {
        ++checked;
        std::string got = hex(mmrl::aes_cbc_decrypt(unhex(c.cipher), unhex(c.key), unhex("000102030405060708090a0b0c0d0e0f")));
        if (got != plain) fail("aes cbc", c.key, plain, got);
    }
    struct Pad {
        std::string in, out;
    } pads[] = {{std::string("abc\x03\x03\x03", 6), "abc"}, {std::string("abcd\x01", 5), "abcd"}, {std::string("ab\x00", 3), ""},
                {std::string("ab\x05", 3), ""}};
    for (const Pad &p : pads) {
        ++checked;
        if (mmrl::unpad_pkcs7(p.in) != p.out) fail("unpad", hex(p.in), hex(p.out), hex(mmrl::unpad_pkcs7(p.in)));
    }
    ++checked;
    bool threw = false;
    try {
        mmrl::aes_cbc_decrypt(std::string(15, 'x'), std::string(16, 'k'), std::string(16, '\0'));
    } catch (const std::invalid_argument &) {
        threw = true;
    }
    if (!threw) fail("aes", "15 bytes", "an error", "no error");
}

}  // namespace

int main(int argc, char **argv) {
    std::ifstream file(argc > 1 ? argv[1] : MMRL_TEST_FIXTURES "/manifest_vectors.json", std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    Value root;
    if (!mmrl::read_json(text, root) || !root.is_object()) {
        std::fprintf(stderr, "cannot read manifest_vectors.json\n");
        return 1;
    }
    check_manifests(root, "m3u8");
    check_manifests(root, "mpd");
    check_manifests(root, "ism");
    check_small(root);
    check_hls_media(root);
    check_piff(root);
    check_aes();
    std::printf("%d checks, %d failures\n", checked, failures);
    return failures ? 1 : 0;
}
