/*
 * Runs a program with arguments (never through a shell) and collects what it
 * writes, for ffmpeg and ffprobe.
 */
#ifndef MMRL_PROCESS_HPP
#define MMRL_PROCESS_HPP

#include <functional>
#include <string>
#include <vector>

namespace mmrl {

struct ProcessResult {
    bool started = false; /* False when the program could not be run at all. */
    int exit_code = -1;
    std::string out;
    std::string err;
};

/* Polled about ten times a second; return true to kill the program. */
using StopFn = std::function<bool()>;

/*
 * Runs argv[0], found on PATH when it has no directory part, with stdin
 * closed, or reading input when that is given (Popen's input=). Keeps up to
 * max_output bytes of each stream: the start of stdout and the end of stderr.
 */
ProcessResult run_process(const std::vector<std::string> &argv, const StopFn &stop = {},
                          std::size_t max_output = 64u * 1024 * 1024, const std::string *input = nullptr);

/*
 * Python's Popen(command, shell=True, text=True, stdout=PIPE): runs command
 * through /bin/sh -c (on Windows, "%ComSpec% /c "command""), with standard
 * input and standard error shared with this process, and collects standard
 * output with universal newlines. returncode is Python's: -signal when a
 * signal ended the program. started is false when the shell could not run.
 */
struct ShellResult {
    bool started = false;
    int returncode = -1;
    std::string out;
};
ShellResult run_shell_capture(const std::string &command);

/* The command line Windows passes to CreateProcess for argv (exposed for tests). */
std::string windows_command_line(const std::vector<std::string> &argv);

/* argv as a POSIX shell would need it quoted, for log messages (yt-dlp's shell_quote). */
std::string shell_quote(const std::vector<std::string> &argv);

}  // namespace mmrl

#endif
