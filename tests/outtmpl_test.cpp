/*
 * Output template and file name tests. The cases in
 * tests/fixtures/outtmpl_vectors.json were written by yt-dlp itself
 * (tests/tools/gen_outtmpl_vectors.py), so MMRL must give the same output.
 */
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

#include "internal.hpp"
#include "outtmpl.hpp"

using mmrl::Value;

namespace {

int failures = 0;
int checked = 0;

void fail(const std::string &what, const std::string &input, const std::string &expected, const std::string &got) {
    ++failures;
    if (failures <= 60) {
        std::fprintf(stderr, "%s mismatch for [%s]\n  expected: [%s]\n  got:      [%s]\n", what.c_str(), input.c_str(),
                     expected.c_str(), got.c_str());
    }
}

const std::string &str(const Value &obj, const char *key) {
    static const std::string empty;
    const Value *v = obj.find(key);
    return v && v->is_string() ? v->as_string() : empty;
}

bool flag(const Value &obj, const char *key) {
    const Value *v = obj.find(key);
    return v && v->type() == Value::Type::Bool && v->as_bool();
}

/* Template behaviour this port deliberately does not share with yt-dlp. */
bool known_difference(const std::string &tmpl) {
    (void)tmpl;
    return false;
}

void check_templates(const Value &root) {
    const Value &info = *root.find("info");
    for (const Value &c : root.find("templates")->items()) {
        if (!c.find("output")) continue; /* yt-dlp raised; MMRL may do better, as for %x. */
        const std::string &tmpl = str(c, "template");
        if (known_difference(tmpl)) continue;
#ifdef _WIN32
        /* %q quotes for the system's shell, as yt-dlp does; these cases were made with POSIX quoting. */
        if (tmpl.find(")q") != std::string::npos) continue;
#endif
        mmrl::TemplateOptions options;
        options.sanitize = flag(c, "sanitize");
        const Value &params = *c.find("params");
        options.restrict_filenames = flag(params, "restrictfilenames");
        if (const Value *na = params.find("outtmpl_na_placeholder")) options.na_placeholder = na->as_string();
        Value data = info;
        if (const Value *overrides = c.find("info_overrides")) {
            for (const auto &m : overrides->members()) data.set(m.first, m.second);
        }
        std::string got;
        try {
            got = mmrl::evaluate_template(tmpl, data, options);
        } catch (const mmrl::Error &e) {
            got = std::string("<error: ") + e.what() + ">";
        }
        ++checked;
        const std::string &expected = str(c, "output");
        if (got != expected) {
            std::string label = tmpl + (options.sanitize ? " (sanitized" : " (raw") +
                                (options.restrict_filenames ? ", restricted)" : ")");
            fail("template", label, expected, got);
        }
    }
}

void check_filenames(const Value &root) {
    for (const Value &c : root.find("filenames")->items()) {
        bool restricted = flag(c, "restricted");
        std::string got = mmrl::sanitize_filename(str(c, "input"), restricted);
        ++checked;
        if (got != str(c, "output")) fail(restricted ? "restricted filename" : "filename", str(c, "input"), str(c, "output"), got);
    }
}

void check_paths(const Value &root) {
#ifndef _WIN32
    for (const Value &c : root.find("paths")->items()) {
        std::string got = mmrl::sanitize_path(str(c, "input"), true);
        ++checked;
        if (got != str(c, "output")) fail("path", str(c, "input"), str(c, "output"), got);
    }
#else
    (void)root;
#endif
}

void check_extra() {
    /* Device names are made safe, which yt-dlp does not do. */
    struct {
        const char *in, *out;
    } paths[] = {{"CON", "CON_"}, {"a/nul.txt", "a/nul_.txt"}, {"com1.mp4", "com1_.mp4"}, {"console", "console"}};
    for (const auto &p : paths) {
        std::string got = mmrl::sanitize_path(p.in, true);
#ifdef _WIN32
        /* Windows joins the parts with its own separator, as yt-dlp's sanitize_path does. */
        for (char &ch : got) {
            if (ch == '\\') ch = '/';
        }
#endif
        ++checked;
        if (got != p.out) fail("device path", p.in, p.out, got);
    }
    /* A bad template is an error. */
    const char *bad[] = {"%(title)", "%(title)y", "%(title"};
    for (const char *t : bad) {
        ++checked;
        try {
            mmrl::evaluate_template(t, Value::object(), mmrl::TemplateOptions());
            fail("bad template", t, "<error>", "<no error>");
        } catch (const mmrl::Error &) {
        }
    }
}

}  // namespace

int main(int argc, char **argv) {
    /* Another vector file can be named, for example one from a fuzzing run. */
    std::ifstream file(argc > 1 ? argv[1] : MMRL_TEST_FIXTURES "/outtmpl_vectors.json", std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    Value root;
    if (!mmrl::read_json(text, root) || !root.is_object()) {
        std::fprintf(stderr, "cannot read outtmpl_vectors.json\n");
        return 1;
    }
    check_templates(root);
    check_filenames(root);
    check_paths(root);
    check_extra();
    std::printf("%d checks, %d failures\n", checked, failures);
    return failures ? 1 : 0;
}
