/*
 * Python's netrc module, rule for rule, including its quirks: a comment is
 * only skipped to the end of its line when "#" stands alone on the line it
 * started (or follows an entry's tokens on their line), the line number
 * counts the newlines the token reader has passed, and the rest of a line
 * that is skipped is not counted.
 */
#include "netrc.hpp"

#include "outtmpl.hpp"
#include "value.hpp"

namespace mmrl {

namespace {

std::string repr(const std::string &s) { return python_repr(Value::string(s)); }

/* netrc._netrclex over a string. */
class Lexer {
public:
    explicit Lexer(const std::string &text) : text_(text) {}

    int lineno = 1;

    /* read(1): "" at the end. */
    bool read_char(char &ch) {
        if (pos_ >= text_.size()) return false;
        ch = text_[pos_++];
        if (ch == '\n') ++lineno;
        return true;
    }

    /* instream.readline(): up to and including the next "\n"; does not count the line. */
    std::string readline() {
        std::size_t end = text_.find('\n', pos_);
        end = end == std::string::npos ? text_.size() : end + 1;
        std::string line = text_.substr(pos_, end - pos_);
        pos_ = end;
        return line;
    }

    /* get_token: nothing at the end of the text. */
    std::optional<std::string> get_token() {
        if (!pushback_.empty()) {
            std::optional<std::string> t = pushback_.front();
            pushback_.erase(pushback_.begin());
            return t;
        }
        char ch;
        while (read_char(ch)) {
            if (whitespace(ch)) continue;
            std::string token;
            if (ch == '"') {
                while (read_char(ch)) {
                    if (ch == '"') return token;
                    if (ch == '\\' && !read_char(ch)) return token;
                    token += ch;
                }
                return token; /* The text ended inside the quotes. */
            }
            if (ch == '\\' && !read_char(ch)) return token;
            token += ch;
            while (read_char(ch)) {
                if (whitespace(ch)) return token;
                if (ch == '\\' && !read_char(ch)) return token;
                token += ch;
            }
            return token;
        }
        return std::nullopt;
    }

    void push_token(std::optional<std::string> token) { pushback_.push_back(std::move(token)); }

private:
    static bool whitespace(char c) { return c == '\n' || c == '\t' || c == '\r' || c == ' '; }

    const std::string &text_;
    std::size_t pos_ = 0;
    std::vector<std::optional<std::string>> pushback_;
};

bool starts_hash(const std::optional<std::string> &t) { return t && !t->empty() && (*t)[0] == '#'; }

}  // namespace

NetrcParseError::NetrcParseError(const std::string &msg, const std::string &file, int lineno)
    : std::runtime_error(msg + " (" + file + ", line " + std::to_string(lineno) + ")") {}

std::string universal_newlines(const std::string &text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r') {
            out += '\n';
            if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
        } else {
            out += text[i];
        }
    }
    return out;
}

Netrc::Netrc(const std::string &text, const std::string &file) {
    Lexer lexer(text);
    for (;;) {
        const int saved_lineno = lexer.lineno;
        const std::optional<std::string> tt = lexer.get_token();
        if (!tt) break;
        std::optional<std::string> entryname;
        if (starts_hash(tt)) {
            if (lexer.lineno == saved_lineno && tt->size() == 1) lexer.readline();
            continue;
        } else if (*tt == "machine") {
            entryname = lexer.get_token();
        } else if (*tt == "default") {
            entryname = std::string("default");
        } else if (*tt == "macdef") {
            entryname = lexer.get_token();
            std::vector<std::string> &lines = macros_[entryname.value_or("")];
            lines.clear();
            for (;;) {
                std::string line = lexer.readline();
                if (line.empty()) throw NetrcParseError("Macro definition missing null line terminator.", file, lexer.lineno);
                if (line == "\n") break;
                lines.push_back(std::move(line));
            }
            continue;
        } else {
            throw NetrcParseError("bad toplevel token " + repr(*tt), file, lexer.lineno);
        }

        if (!entryname || entryname->empty()) throw NetrcParseError("missing " + repr(*tt) + " name", file, lexer.lineno);

        NetrcEntry entry;
        hosts_[*entryname] = entry;
        for (;;) {
            const int prev_lineno = lexer.lineno;
            std::optional<std::string> t = lexer.get_token();
            if (starts_hash(t)) {
                if (lexer.lineno == prev_lineno) lexer.readline();
                continue;
            }
            if (!t || *t == "machine" || *t == "default" || *t == "macdef") {
                hosts_[*entryname] = entry;
                lexer.push_token(std::move(t));
                break;
            } else if (*t == "login" || *t == "user") {
                entry.login = lexer.get_token().value_or("");
            } else if (*t == "account") {
                entry.account = lexer.get_token().value_or("");
            } else if (*t == "password") {
                entry.password = lexer.get_token().value_or("");
            } else {
                throw NetrcParseError("bad follower token " + repr(*t), file, lexer.lineno);
            }
        }
    }
}

std::optional<NetrcEntry> Netrc::authenticators(const std::string &host) const {
    auto it = hosts_.find(host);
    if (it != hosts_.end()) return it->second;
    it = hosts_.find("default");
    if (it != hosts_.end()) return it->second;
    return std::nullopt;
}

}  // namespace mmrl
