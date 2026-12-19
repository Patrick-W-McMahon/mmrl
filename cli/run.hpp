/*
 * The run loop of the `mmrl` command: what yt-dlp's YoutubeDL does with
 * the settings parse_options builds. For each URL it discovers the media,
 * works through playlists, applies the filters and the download archive,
 * prints what --print and its relatives ask for, then downloads and
 * post-processes with the library, printing progress as yt-dlp does.
 */
#ifndef MMRL_CLI_RUN_HPP
#define MMRL_CLI_RUN_HPP

#include "cli.hpp"
#include "mmrl/mmrl.h"

#include <functional>
#include <optional>
#include <string>

namespace mmrl::cli {

/* Where a run writes and what it may ask of the system, so tests can stand in for it. */
struct RunIo {
    std::function<void(const std::string &)> out; /* Standard output. */
    std::function<void(const std::string &)> err; /* Standard error. */
    bool out_tty = false;                         /* Standard output is a terminal that takes escape codes. */
    bool err_tty = false;                         /* Standard error is one. */
    /* An environment variable ($TERM, $NO_COLOR), or nullopt when it isn't set. NULL: none is set. */
    std::function<std::optional<std::string>(const std::string &name)> getenv;
    /*
     * --bidi-workaround: starts bidiv or fribidi and gives back a function
     * that passes a message through it, or NULL when neither can be run.
     * NULL: there is no such program.
     */
    std::function<std::function<std::string(const std::string &)>()> start_bidi;
    /* --console-title where the console takes no terminal codes (an older Windows console). NULL: none. */
    std::function<void(const std::string &title)> set_console_title;
    std::function<void(double seconds)> sleep;
    /* Seconds since the epoch, with fractions. NULL: now. */
    std::function<double()> clock;
    /* --wait-for-video: waits, and returns true if Ctrl+C was pressed meanwhile. NULL: sleep. */
    std::function<bool(double seconds)> wait;
    std::function<double()> random; /* Uniform in [0, 1). */
    /* One line typed by the user, or nullopt at the end of input (the "-" match filter asks). */
    std::function<std::optional<std::string>()> read_line;
    /* Seconds since the epoch. */
    std::function<long long()> now;
    /* --exec: runs a command through the system shell with the standard streams, returning its exit status. */
    std::function<int(const std::string &command)> shell;
    /* -2 left out: reads a two-factor code without echoing it, after showing prompt. NULL: it can't be asked. */
    std::function<std::string(const std::string &prompt)> get_password;
};

struct RunContext {
    std::string adapter_dir;
    mmrl_fetch_fn fetch = nullptr; /* NULL: the built-in transport. */
    void *fetch_user_data = nullptr;
    bool disable_builtin_transport = false;
    bool disable_generic = false;
    /* Whether ffmpeg can be run, for the default format (yt-dlp merges only with ffmpeg). NULL: look for it. */
    std::function<bool()> ffmpeg_available;
    RunIo io;
};

/*
 * yt-dlp's YoutubeDL.download for the URLs in opts. Returns the exit
 * status: 0, 1 when something failed, 101 when the run was stopped early
 * (--max-downloads, --break-on-existing and the like).
 */
int run_downloads(const ParsedOptions &opts, RunContext &context);

/*
 * The warnings from reading the options, as run_downloads reports them first,
 * for a run that stops before it starts (no URL given).
 */
void report_startup_messages(const ParsedOptions &opts, RunContext &context);

/* The helpers yt-dlp's progress lines use, exposed for tests. */
std::string format_bytes(std::optional<double> bytes);
std::string format_seconds(std::optional<double> seconds);
std::string format_eta(std::optional<double> seconds);
std::string format_speed(std::optional<double> speed);
std::string format_percent(std::optional<double> percent);

}  // namespace mmrl::cli

#endif
