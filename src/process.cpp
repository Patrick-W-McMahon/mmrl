#include "process.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

namespace mmrl {

namespace {

/* Keeps the first max bytes. */
void keep_head(std::string &buf, const char *data, std::size_t n, std::size_t max) {
    if (buf.size() >= max) return;
    buf.append(data, std::min(n, max - buf.size()));
}

/* Keeps the last max bytes. */
void keep_tail(std::string &buf, const char *data, std::size_t n, std::size_t max) {
    buf.append(data, n);
    if (buf.size() > max) buf.erase(0, buf.size() - max);
}

}  // namespace

std::string windows_command_line(const std::vector<std::string> &argv) {
    /* Python's subprocess.list2cmdline, which is what yt-dlp hands CreateProcess. */
    std::string line;
    for (std::size_t a = 0; a < argv.size(); ++a) {
        const std::string &s = argv[a];
        if (a) line += ' ';
        const bool quote = s.empty() || s.find_first_of(" \t") != std::string::npos;
        if (quote) line += '"';
        std::size_t backslashes = 0;
        for (char c : s) {
            if (c == '\\') {
                ++backslashes;
            } else if (c == '"') {
                line.append(backslashes * 2 + 1, '\\');
                line += '"';
                backslashes = 0;
            } else {
                line.append(backslashes, '\\');
                backslashes = 0;
                line += c;
            }
        }
        line.append(backslashes * (quote ? 2 : 1), '\\');
        if (quote) line += '"';
    }
    return line;
}

std::string shell_quote(const std::vector<std::string> &argv) {
    std::string out;
    for (std::size_t a = 0; a < argv.size(); ++a) {
        const std::string &s = argv[a];
        if (a) out += ' ';
        bool plain = !s.empty();
        for (unsigned char c : s) {
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  std::strchr("_@%+=:,./-", c)) ||
                c == 0) {
                plain = false;
            }
        }
        if (plain) {
            out += s;
            continue;
        }
        out += '\'';
        for (char c : s) {
            if (c == '\'') out += "'\"'\"'";
            else out += c;
        }
        out += '\'';
    }
    return out;
}

#ifdef _WIN32

namespace {

std::wstring widen(const std::string &s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &out[0], n);
    return out;
}

/* The same quoting as windows_command_line, on UTF-16 text. */
std::wstring wide_command_line(const std::vector<std::string> &argv) { return widen(windows_command_line(argv)); }

void drain(HANDLE pipe, std::string &buf, std::size_t max, bool tail) {
    char chunk[65536];
    DWORD got = 0;
    while (ReadFile(pipe, chunk, sizeof chunk, &got, nullptr) && got > 0) {
        if (tail) keep_tail(buf, chunk, got, max);
        else keep_head(buf, chunk, got, max);
    }
}

}  // namespace

ProcessResult run_process(const std::vector<std::string> &argv, const StopFn &stop, std::size_t max_output) {
    ProcessResult result;
    if (argv.empty()) return result;
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof sa;
    sa.bInheritHandle = TRUE;
    HANDLE out_read = nullptr, out_write = nullptr, err_read = nullptr, err_write = nullptr;
    if (!CreatePipe(&out_read, &out_write, &sa, 0)) return result;
    if (!CreatePipe(&err_read, &err_write, &sa, 0)) {
        CloseHandle(out_read);
        CloseHandle(out_write);
        return result;
    }
    SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(err_read, HANDLE_FLAG_INHERIT, 0);
    HANDLE null_in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);

    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = null_in;
    si.hStdOutput = out_write;
    si.hStdError = err_write;
    PROCESS_INFORMATION pi{};
    std::wstring line = wide_command_line(argv);
    std::vector<wchar_t> buffer(line.begin(), line.end());
    buffer.push_back(L'\0');
    BOOL ok = CreateProcessW(nullptr, buffer.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(out_write);
    CloseHandle(err_write);
    if (null_in != INVALID_HANDLE_VALUE) CloseHandle(null_in);
    if (!ok) {
        CloseHandle(out_read);
        CloseHandle(err_read);
        return result;
    }
    result.started = true;
    std::thread out_thread([&] { drain(out_read, result.out, max_output, false); });
    std::thread err_thread([&] { drain(err_read, result.err, max_output, true); });
    for (;;) {
        DWORD w = WaitForSingleObject(pi.hProcess, 100);
        if (w == WAIT_OBJECT_0) break;
        if (stop && stop()) {
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, INFINITE);
            break;
        }
    }
    out_thread.join();
    err_thread.join();
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    result.exit_code = static_cast<int>(code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(out_read);
    CloseHandle(err_read);
    return result;
}

#else

ProcessResult run_process(const std::vector<std::string> &argv, const StopFn &stop, std::size_t max_output) {
    ProcessResult result;
    if (argv.empty()) return result;
    int out_pipe[2], err_pipe[2];
    if (pipe(out_pipe) != 0) return result;
    if (pipe(err_pipe) != 0) {
        close(out_pipe[0]);
        close(out_pipe[1]);
        return result;
    }
    for (int fd : {out_pipe[0], err_pipe[0]}) fcntl(fd, F_SETFD, FD_CLOEXEC);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, out_pipe[1], 1);
    posix_spawn_file_actions_adddup2(&actions, err_pipe[1], 2);
    posix_spawn_file_actions_addclose(&actions, out_pipe[1]);
    posix_spawn_file_actions_addclose(&actions, err_pipe[1]);

    std::vector<char *> args;
    for (const std::string &a : argv) args.push_back(const_cast<char *>(a.c_str()));
    args.push_back(nullptr);
    pid_t pid = 0;
    int rc = posix_spawnp(&pid, args[0], &actions, nullptr, args.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(out_pipe[1]);
    close(err_pipe[1]);
    if (rc != 0) {
        close(out_pipe[0]);
        close(err_pipe[0]);
        return result;
    }

    pollfd fds[2] = {{out_pipe[0], POLLIN, 0}, {err_pipe[0], POLLIN, 0}};
    bool open[2] = {true, true};
    bool killed = false;
    char chunk[65536];
    while (open[0] || open[1]) {
        for (int i = 0; i < 2; ++i) fds[i].fd = open[i] ? (i ? err_pipe[0] : out_pipe[0]) : -1;
        int n = poll(fds, 2, 100);
        if (n < 0 && errno != EINTR) break;
        for (int i = 0; i < 2 && n > 0; ++i) {
            if (!open[i] || !(fds[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            ssize_t got = read(fds[i].fd, chunk, sizeof chunk);
            if (got > 0) {
                if (i == 0) keep_head(result.out, chunk, static_cast<std::size_t>(got), max_output);
                else keep_tail(result.err, chunk, static_cast<std::size_t>(got), max_output);
            } else if (got == 0 || (errno != EINTR && errno != EAGAIN)) {
                open[i] = false;
            }
        }
        if (!killed && stop && stop()) {
            kill(pid, SIGKILL);
            killed = true;
        }
    }
    close(out_pipe[0]);
    close(err_pipe[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    result.started = true;
    if (WIFEXITED(status)) result.exit_code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) result.exit_code = 128 + WTERMSIG(status);
    return result;
}

#endif

}  // namespace mmrl
