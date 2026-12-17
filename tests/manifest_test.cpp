/*
 * HLS, DASH and Smooth Streaming manifest tests. The cases in
 * tests/fixtures/manifest_vectors.json were written by yt-dlp itself
 * (tests/tools/gen_manifest_vectors.py), so MMRL must give the same formats.
 */
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "internal.hpp"
#include "manifest.hpp"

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
    std::printf("%d checks, %d failures\n", checked, failures);
    return failures ? 1 : 0;
}
