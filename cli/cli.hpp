/*
 * The `mmrl` command: its options, configuration files and the checks that
 * turn a command line into the settings a run uses. The settings keep the
 * names yt-dlp gives the options it hands to YoutubeDL, so a command line
 * means the same thing to both programs.
 */
#ifndef MMRL_CLI_CLI_HPP
#define MMRL_CLI_CLI_HPP

#include "optparse.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace mmrl::cli {

/* Adds every option to p. */
void add_options(Parser &p);
/* A parser with every option and the version set. */
std::unique_ptr<Parser> make_parser();

/* What parse_options needs from the system, so tests can stand in for it. */
struct Environment {
    std::function<std::optional<std::string>(const std::string &)> getenv;
    /* The whole file, or nullopt if it can't be opened. */
    std::function<std::optional<std::string>(const std::string &)> read_file;
    std::function<bool(const std::string &)> is_dir;
    std::function<bool(const std::string &)> exists;
    /* os.path.realpath. */
    std::function<std::string(const std::string &)> realpath;
    /* Everything on standard input. what is shown first ("options", "URLs"); empty shows nothing. */
    std::function<std::string(const std::string &what)> read_stdin;
    /* Reads a password without echoing it. */
    std::function<std::string(const std::string &prompt)> get_password;
    std::string executable_dir;
    bool windows = false;

    static Environment system(const std::string &argv0);
};

/* os.path.expandvars(os.path.expanduser(path)), as yt-dlp's expand_path. */
std::string expand_path(const std::string &path, const Environment &env);
/* os.path.join for two parts. */
std::string join_path(const std::string &a, const std::string &b, bool windows);

/* A run that should end now: print message to standard error and exit with status. */
struct ExitRequest {
    int status = 0;
    std::string message;
};

struct ParsedOptions {
    Value ydl_opts = Value::object(); /* The settings, under yt-dlp's names. */
    Value options = Value::object();  /* Every option's value after the checks. */
    std::vector<std::string> urls;
    std::vector<std::string> warnings, deprecations;
    bool print_help = false;
    bool print_version = false;
    std::string debug_text; /* "[debug] Command-line config: ..." lines, when --verbose was given. */
    /* --cookies, with ~ and $VARS expanded as load_cookies expands it. */
    std::optional<std::string> cookie_file;
    /* --cookies-from-browser, with the profile expanded as _parse_browser_specification expands it. */
    struct BrowserCookies {
        std::string browser;
        std::optional<std::string> profile, keyring, container;
    };
    std::optional<BrowserCookies> cookies_from_browser;
    /* Where the cache is kept, expanded as yt-dlp's Cache expands it; nullopt with --no-cache-dir. */
    std::optional<std::string> cache_dir;
    bool rm_cache_dir = false; /* --rm-cache-dir. */
};

/*
 * yt-dlp's parse_options: reads the command line and, unless
 * ignore_config_files, the configuration files; checks the options; and
 * builds the settings. Throws UsageError (exit status 2) for a bad option
 * and ExitRequest for an unreadable batch file.
 */
ParsedOptions parse_options(Parser &parser, const std::vector<std::string> &argv, bool ignore_config_files,
                            const Environment &env);

/* One --playlist-items segment: a single index, or a slice (start, end, step). */
struct PlaylistItem {
    bool is_slice = false;
    long long index = 0;
    std::optional<long long> start, step;
    std::optional<double> end; /* May be infinite. */
};
/* PlaylistEntries.parse_playlist_items. Throws std::invalid_argument with yt-dlp's message. */
std::vector<PlaylistItem> parse_playlist_items(const std::string &spec);

}  // namespace mmrl::cli

#endif
