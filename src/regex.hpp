/*
 * Regular expressions with the syntax and matching of Python's re module.
 *
 * yt-dlp's site code finds what it needs in pages with Python regexes, so
 * adapters get the same language: lookbehind, named groups, inline flags,
 * atomic groups, possessive repeats and conditionals, matched a code point
 * at a time as Python matches str patterns. The engine is MMRL's own: a
 * backtracking machine with its own stack, so a long page cannot overflow
 * the C++ stack, and a step budget, so a slow pattern ends with an error
 * instead of running on.
 */
#ifndef MMRL_REGEX_HPP
#define MMRL_REGEX_HPP

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mmrl {
namespace regex {

/* Python's re flag values. */
enum Flag : unsigned {
    kIgnoreCase = 2,
    kMultiline = 8,
    kDotAll = 16,
    kUnicode = 32,
    kVerbose = 64,
    kAscii = 256,
};

/* A pattern Python would refuse, with Python's reason, such as "nothing to repeat at position 0". */
struct PatternError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/* A match that needed more steps than the budget allows. */
struct TooSlow : std::runtime_error {
    TooSlow() : std::runtime_error("the regular expression took too long on this text") {}
};

/* Text as the engine reads it: code points, with each one's byte offset in the UTF-8 it came from. */
struct Text {
    std::u32string chars;
    std::vector<std::size_t> offsets; /* offsets[i]: where chars[i] starts; one more at the end. */

    /* Bytes that are not UTF-8 become U+DC80..U+DCFF, as Python's surrogateescape does. */
    static Text from_utf8(std::string_view utf8);
    std::size_t size() const { return chars.size(); }
};

void append_utf8(std::string &out, char32_t cp);
std::string to_utf8(std::u32string_view s);

struct Program;

class Pattern {
public:
    /* re.compile(pattern, flags). Throws PatternError. */
    static Pattern compile(std::string_view pattern, unsigned flags = 0);

    /* Spans for group 0 and each group, as code point positions; -1 for a group that took no part. */
    struct Match {
        std::vector<std::ptrdiff_t> spans; /* 2 * (groups + 1) */
        std::ptrdiff_t start(std::size_t g = 0) const { return spans[2 * g]; }
        std::ptrdiff_t end(std::size_t g = 0) const { return spans[2 * g + 1]; }
        bool matched(std::size_t g) const { return spans[2 * g] >= 0; }
    };

    enum class Mode { kSearch, kMatch, kFullMatch };

    /*
     * Pattern.search / match / fullmatch from pos, reading text up to endpos.
     * must_advance refuses an empty match at pos, as re.finditer and re.sub
     * do after an empty match. Throws TooSlow past the step budget.
     */
    std::optional<Match> exec(const Text &text, std::size_t pos, Mode mode = Mode::kSearch,
                              bool must_advance = false, std::size_t endpos = static_cast<std::size_t>(-1)) const;

    std::size_t groups() const;
    /* Group names and numbers, in the order the names appear. */
    const std::vector<std::pair<std::string, std::size_t>> &names() const;
    std::optional<std::size_t> group_index(std::string_view name) const;

    /* Steps a single exec may take before TooSlow. */
    void set_step_budget(std::uint64_t steps) { budget_ = steps; }

private:
    std::shared_ptr<const Program> program_;
    std::uint64_t budget_ = 50'000'000;
};

/*
 * re.sub's template: \1, \g<1>, \g<name> and the usual escapes. Throws
 * PatternError for what Python refuses, such as a bad escape or an unknown group.
 */
class Template {
public:
    static Template parse(std::string_view repl, const Pattern &pattern);
    std::string expand(const Text &text, const Pattern::Match &m) const;

private:
    struct Piece {
        std::string literal;
        std::ptrdiff_t group = -1; /* -1: literal */
    };
    std::vector<Piece> pieces_;
};

/* Every match from pos onward, as re.finditer finds them. */
std::vector<Pattern::Match> find_all(const Pattern &pattern, const Text &text, std::size_t pos = 0);

/* re.sub with repl called for each match: at most count replacements (0: no limit); *made gets the number. */
std::string substitute(const Pattern &pattern, const Text &text,
                       const std::function<std::string(const Pattern::Match &)> &repl, std::size_t count = 0,
                       std::size_t *made = nullptr);

/* re.escape */
std::string escape(std::string_view s);

/* The code point classes Python's re uses for \d, \w and \s with str patterns. */
bool is_unicode_digit(char32_t c);
bool is_unicode_word(char32_t c);
bool is_unicode_space(char32_t c);

}  // namespace regex
}  // namespace mmrl

#endif
