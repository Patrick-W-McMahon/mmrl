/*
 * Python-style regular expressions on top of std::regex.
 *
 * yt-dlp options such as --parse-metadata and --replace-in-metadata take
 * Python regexes. PyRegex translates the common Python syntax (named
 * groups, inline flags, \A, \Z, Python's "$", lone braces) into ECMAScript
 * and does re.search and re.subn as Python does, a character at a time
 * (std::wregex on the decoded text). Patterns std::regex cannot
 * express, such as lookbehind, are refused with Error(MMRL_ERR_INVALID_ARGUMENT).
 */
#ifndef MMRL_PYREGEX_HPP
#define MMRL_PYREGEX_HPP

#include <cstddef>
#include <memory>
#include <optional>
#include <regex>
#include <string>
#include <utility>
#include <vector>

namespace mmrl {

class PyRegex {
public:
    struct Match {
        /* One per group, 0 included; nullopt for a group that took no part. */
        std::vector<std::optional<std::string>> groups;
        std::size_t start = 0, end = 0;
        /* (name, value) for each named group, in the order the names appear in the pattern. */
        std::vector<std::pair<std::string, std::optional<std::string>>> named() const;
        const PyRegex *re = nullptr;
    };

    explicit PyRegex(const std::string &pattern);

    /* re.search */
    std::optional<Match> search(const std::string &text) const;
    /* re.subn: the result and how many replacements were made. */
    std::pair<std::string, std::size_t> subn(const std::string &repl, const std::string &text) const;

    const std::string &pattern() const { return pattern_; }
    const std::string &translated() const { return translated_; }
    const std::vector<std::pair<std::string, std::size_t>> &names() const { return names_; }

    /* Text as std::wregex sees it: UTF-32 (UTF-16 on Windows), with each unit's byte offset. */
    struct Wide {
        std::wstring text;
        std::vector<std::size_t> offsets; /* offsets[i]: where unit i starts in the UTF-8 text; one more at the end. */
    };

private:
    bool search_at(const Wide &text, std::size_t pos, bool continuous, bool not_null, Match &out) const;

    std::string pattern_;
    std::string translated_;
    std::vector<std::pair<std::string, std::size_t>> names_; /* name -> group number */
    std::size_t group_count_ = 0;
    bool multiline_ = false;
    std::shared_ptr<std::wregex> re_;
    /* The pattern after one character of any kind, to search from where the text goes on before. */
    std::shared_ptr<std::wregex> shifted_;
};

}  // namespace mmrl

#endif
