#include "xml.hpp"

#include <map>
#include <stdexcept>

namespace mmrl::xml {

const std::string *Element::attribute(std::string_view key) const {
    for (const auto &a : attributes) {
        if (a.first == key) return &a.second;
    }
    return nullptr;
}

const Element *Element::find(std::string_view n, std::string_view local) const {
    for (const auto &c : children) {
        if (c->ns == n && c->name == local) return c.get();
    }
    return nullptr;
}

std::vector<const Element *> Element::find_all(std::string_view n, std::string_view local) const {
    std::vector<const Element *> out;
    for (const auto &c : children) {
        if (c->ns == n && c->name == local) out.push_back(c.get());
    }
    return out;
}

namespace {

constexpr int kMaxDepth = 256;
constexpr std::size_t kMaxElements = 4u * 1024u * 1024u;

[[noreturn]] void fail(const char *what) { throw std::runtime_error(std::string("malformed XML: ") + what); }

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

bool is_name_char(char c) {
    unsigned char u = static_cast<unsigned char>(c);
    return u >= 0x80 || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c == '-' || c == '.' || c == ':';
}

void append_utf8(std::string &out, unsigned long cp) {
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

/* Decodes entity and character references in s. */
std::string decode(std::string_view s, bool attribute) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        char c = s[i];
        if (c == '&') {
            std::size_t semi = s.find(';', i + 1);
            if (semi == std::string_view::npos || semi - i > 12) fail("bad reference");
            std::string_view name = s.substr(i + 1, semi - i - 1);
            if (name == "lt") out += '<';
            else if (name == "gt") out += '>';
            else if (name == "amp") out += '&';
            else if (name == "quot") out += '"';
            else if (name == "apos") out += '\'';
            else if (name.size() > 1 && name[0] == '#') {
                bool hex = name[1] == 'x';
                std::string_view digits = name.substr(hex ? 2 : 1);
                if (digits.empty()) fail("bad character reference");
                unsigned long v = 0;
                for (char d : digits) {
                    int x;
                    if (d >= '0' && d <= '9') x = d - '0';
                    else if (hex && d >= 'a' && d <= 'f') x = d - 'a' + 10;
                    else if (hex && d >= 'A' && d <= 'F') x = d - 'A' + 10;
                    else fail("bad character reference");
                    v = v * (hex ? 16 : 10) + static_cast<unsigned long>(x);
                    if (v > 0x10FFFF) fail("bad character reference");
                }
                if (v == 0 || (v >= 0xD800 && v <= 0xDFFF)) fail("bad character reference");
                append_utf8(out, v);
            } else {
                fail("unknown entity");
            }
            i = semi + 1;
        } else if (attribute && (c == '\t' || c == '\n' || c == '\r')) {
            /* Attribute value normalization. A CR LF pair becomes one space. */
            if (c == '\r' && i + 1 < s.size() && s[i + 1] == '\n') ++i;
            out += ' ';
            ++i;
        } else if (c == '\r') {
            out += '\n';
            if (i + 1 < s.size() && s[i + 1] == '\n') ++i;
            ++i;
        } else {
            out += c;
            ++i;
        }
    }
    return out;
}

class Parser {
public:
    explicit Parser(std::string_view doc) : s_(doc) {}

    std::unique_ptr<Element> run() {
        if (s_.substr(0, 3) == "\xEF\xBB\xBF") pos_ = 3;
        skip_misc(true);
        if (pos_ >= s_.size() || s_[pos_] != '<') fail("no root element");
        auto root = element(0, {});
        skip_misc(false);
        if (pos_ != s_.size()) fail("content after the root element");
        return root;
    }

private:
    using Scope = std::map<std::string, std::string, std::less<>>;

    bool starts(std::string_view p) const { return s_.substr(pos_, p.size()) == p; }

    void skip_until(std::string_view end, const char *what) {
        std::size_t e = s_.find(end, pos_);
        if (e == std::string_view::npos) fail(what);
        pos_ = e + end.size();
    }

    void skip_spaces() {
        while (pos_ < s_.size() && is_space(s_[pos_])) ++pos_;
    }

    /* Spaces, comments, processing instructions and (before the root) a DOCTYPE. */
    void skip_misc(bool prolog) {
        for (;;) {
            skip_spaces();
            if (starts("<!--")) {
                skip_until("-->", "unterminated comment");
            } else if (starts("<?")) {
                skip_until("?>", "unterminated processing instruction");
            } else if (prolog && starts("<!DOCTYPE")) {
                /* Skipped whole, internal subset included; its declarations are never used. */
                int bracket = 0;
                for (pos_ += 9; pos_ < s_.size(); ++pos_) {
                    char c = s_[pos_];
                    if (c == '[') ++bracket;
                    else if (c == ']') --bracket;
                    else if (c == '>' && bracket <= 0) break;
                    else if (c == '"' || c == '\'') {
                        std::size_t e = s_.find(c, pos_ + 1);
                        if (e == std::string_view::npos) fail("unterminated DOCTYPE");
                        pos_ = e;
                    }
                }
                if (pos_ >= s_.size()) fail("unterminated DOCTYPE");
                ++pos_;
            } else {
                return;
            }
        }
    }

    std::string_view name() {
        std::size_t start = pos_;
        while (pos_ < s_.size() && is_name_char(s_[pos_])) ++pos_;
        if (pos_ == start) fail("expected a name");
        return s_.substr(start, pos_ - start);
    }

    static std::pair<std::string_view, std::string_view> split(std::string_view qname) {
        std::size_t colon = qname.find(':');
        if (colon == std::string_view::npos) return {{}, qname};
        if (colon == 0 || colon + 1 == qname.size()) fail("bad qualified name");
        return {qname.substr(0, colon), qname.substr(colon + 1)};
    }

    static const std::string &resolve(const Scope &scope, std::string_view prefix) {
        auto it = scope.find(prefix);
        if (it == scope.end()) {
            if (prefix == "xml") {
                static const std::string xml_ns = "http://www.w3.org/XML/1998/namespace";
                return xml_ns;
            }
            if (prefix.empty()) {
                static const std::string none;
                return none;
            }
            fail("undeclared namespace prefix");
        }
        return it->second;
    }

    std::unique_ptr<Element> element(int depth, const Scope &parent_scope) {
        if (depth >= kMaxDepth) fail("nesting is too deep");
        if (++count_ > kMaxElements) fail("too many elements");
        ++pos_; /* '<' */
        std::string_view qname = name();

        std::vector<std::pair<std::string_view, std::string>> raw;
        Scope scope = parent_scope;
        for (;;) {
            std::size_t before = pos_;
            skip_spaces();
            if (pos_ >= s_.size()) fail("unterminated tag");
            if (s_[pos_] == '>' || s_[pos_] == '/') break;
            if (pos_ == before) fail("expected a space between attributes");
            std::string_view an = name();
            skip_spaces();
            if (pos_ >= s_.size() || s_[pos_] != '=') fail("expected '='");
            ++pos_;
            skip_spaces();
            if (pos_ >= s_.size() || (s_[pos_] != '"' && s_[pos_] != '\'')) fail("expected a quoted value");
            char q = s_[pos_++];
            std::size_t end = s_.find(q, pos_);
            if (end == std::string_view::npos) fail("unterminated attribute value");
            std::string_view rawv = s_.substr(pos_, end - pos_);
            if (rawv.find('<') != std::string_view::npos) fail("'<' in an attribute value");
            std::string v = decode(rawv, true);
            pos_ = end + 1;
            if (an == "xmlns") {
                scope[""] = v;
            } else if (an.substr(0, 6) == "xmlns:") {
                scope[std::string(an.substr(6))] = v;
            } else {
                for (const auto &r : raw) {
                    if (r.first == an) fail("duplicate attribute");
                }
                raw.emplace_back(an, std::move(v));
            }
        }

        auto e = std::make_unique<Element>();
        auto [prefix, local] = split(qname);
        e->ns = resolve(scope, prefix);
        e->name = std::string(local);
        for (auto &r : raw) {
            auto [ap, al] = split(r.first);
            std::string key = ap.empty() ? std::string(al) : "{" + resolve(scope, ap) + "}" + std::string(al);
            for (const auto &a : e->attributes) {
                if (a.first == key) fail("duplicate attribute");
            }
            e->attributes.emplace_back(std::move(key), std::move(r.second));
        }

        if (s_[pos_] == '/') {
            if (pos_ + 1 >= s_.size() || s_[pos_ + 1] != '>') fail("expected '>'");
            pos_ += 2;
            return e;
        }
        ++pos_; /* '>' */

        std::string text;
        bool before_child = true;
        for (;;) {
            std::size_t lt = s_.find('<', pos_);
            if (lt == std::string_view::npos) fail("unterminated element");
            if (before_child && lt > pos_) {
                text += decode(s_.substr(pos_, lt - pos_), false);
            } else if (lt > pos_) {
                decode(s_.substr(pos_, lt - pos_), false); /* Checked, then dropped (a tail). */
            }
            pos_ = lt;
            if (starts("</")) {
                pos_ += 2;
                if (name() != qname) fail("mismatched end tag");
                skip_spaces();
                if (pos_ >= s_.size() || s_[pos_] != '>') fail("expected '>'");
                ++pos_;
                break;
            } else if (starts("<!--")) {
                skip_until("-->", "unterminated comment");
            } else if (starts("<![CDATA[")) {
                pos_ += 9;
                std::size_t end = s_.find("]]>", pos_);
                if (end == std::string_view::npos) fail("unterminated CDATA section");
                if (before_child) text.append(s_.substr(pos_, end - pos_));
                pos_ = end + 3;
            } else if (starts("<?")) {
                skip_until("?>", "unterminated processing instruction");
            } else if (starts("<!")) {
                fail("unexpected declaration");
            } else {
                if (before_child) {
                    e->has_text = !text.empty();
                    e->text = std::move(text);
                    text.clear();
                    before_child = false;
                }
                e->children.push_back(element(depth + 1, scope));
            }
        }
        if (before_child) {
            e->has_text = !text.empty();
            e->text = std::move(text);
        }
        return e;
    }

    std::string_view s_;
    std::size_t pos_ = 0;
    std::size_t count_ = 0;
};

}  // namespace

std::unique_ptr<Element> parse(std::string_view document) { return Parser(document).run(); }

}  // namespace mmrl::xml
