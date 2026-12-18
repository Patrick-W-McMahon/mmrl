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
    std::function<void(double seconds)> sleep;
    std::function<double()> random; /* Uniform in [0, 1). */
    /* One line typed by the user, or nullopt at the end of input (the "-" match filter asks). */
    std::function<std::optional<std::string>()> read_line;
    /* Seconds since the epoch. */
    std::function<long long()> now;
    /* --exec: runs a command through the system shell with the standard streams, returning its exit status. */
    std::function<int(const std::string &command)> shell;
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

/* The helpers yt-dlp's progress lines use, exposed for tests. */
std::string format_bytes(std::optional<double> bytes);
std::string format_seconds(std::optional<double> seconds);
std::string format_eta(std::optional<double> seconds);
std::string format_speed(std::optional<double> speed);
std::string format_percent(std::optional<double> percent);

}  // namespace mmrl::cli

#endif
