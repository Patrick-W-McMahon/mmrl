/*
 * .netrc files read as Python's netrc module reads them, for yt-dlp's
 * --netrc, --netrc-location and --netrc-cmd.
 */
#ifndef MMRL_NETRC_HPP
#define MMRL_NETRC_HPP

#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace mmrl {

/* netrc.NetrcParseError; what() is its str(): "msg (file, line n)". */
class NetrcParseError : public std::runtime_error {
public:
    NetrcParseError(const std::string &msg, const std::string &file, int lineno);
};

struct NetrcEntry {
    std::string login;
    std::string account;
    std::string password;
};

class Netrc {
public:
    /* Parses text, already read with universal newlines; file names it in errors. Throws NetrcParseError. */
    Netrc(const std::string &text, const std::string &file);

    /* netrc.authenticators: the entry for host, else the default entry, else nothing. */
    std::optional<NetrcEntry> authenticators(const std::string &host) const;

    const std::map<std::string, NetrcEntry> &hosts() const { return hosts_; }
    const std::map<std::string, std::vector<std::string>> &macros() const { return macros_; }

private:
    std::map<std::string, NetrcEntry> hosts_;
    std::map<std::string, std::vector<std::string>> macros_;
};

/* Text as Python's text mode reads it: "\r\n" and "\r" become "\n". */
std::string universal_newlines(const std::string &text);

}  // namespace mmrl

#endif
