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
#include <pthread.h>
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

/* Python's text mode: "\r\n" and "\r" read as "\n". */
std::string universal_newlines_text(const std::string &raw) {
    std::string out;
    out.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\r') {
            out += '\n';
            if (i + 1 < raw.size() && raw[i + 1] == '\n') ++i;
        } else {
            out += raw[i];
        }
    }
    return out;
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

ProcessResult run_process(const std::vector<std::string> &argv, const StopFn &stop, std::size_t max_output,
                          const std::string *input) {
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
    HANDLE null_in = INVALID_HANDLE_VALUE, in_write = nullptr;
    if (input) {
        if (!CreatePipe(&null_in, &in_write, &sa, 0)) null_in = INVALID_HANDLE_VALUE;
        else SetHandleInformation(in_write, HANDLE_FLAG_INHERIT, 0);
    } else {
        null_in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    }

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
        if (in_write) CloseHandle(in_write);
        return result;
    }
    result.started = true;
    std::thread out_thread([&] { drain(out_read, result.out, max_output, false); });
    std::thread err_thread([&] { drain(err_read, result.err, max_output, true); });
    std::thread in_thread;
    if (in_write) {
        in_thread = std::thread([&] {
            std::size_t done = 0;
            while (done < input->size()) {
                DWORD wrote = 0;
                const DWORD n = static_cast<DWORD>(std::min<std::size_t>(input->size() - done, 65536));
                if (!WriteFile(in_write, input->data() + done, n, &wrote, nullptr) || wrote == 0) break;
                done += wrote;
            }
            CloseHandle(in_write);
        });
    }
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
    if (in_thread.joinable()) in_thread.join();
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    result.exit_code = static_cast<int>(code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(out_read);
    CloseHandle(err_read);
    return result;
}


ShellResult run_shell_capture(const std::string &command) {
    ShellResult result;
    std::wstring comspec = L"cmd.exe";
    {
        wchar_t buf[MAX_PATH * 2];
        DWORD n = GetEnvironmentVariableW(L"ComSpec", buf, static_cast<DWORD>(sizeof buf / sizeof buf[0]));
        if (n > 0 && n < sizeof buf / sizeof buf[0]) comspec.assign(buf, n);
    }
    int wn = MultiByteToWideChar(CP_UTF8, 0, command.data(), static_cast<int>(command.size()), nullptr, 0);
    std::wstring wide(static_cast<std::size_t>(wn > 0 ? wn : 0), L'\0');
    if (wn > 0) MultiByteToWideChar(CP_UTF8, 0, command.data(), static_cast<int>(command.size()), &wide[0], wn);
    std::wstring line = comspec + L" /c \"" + wide + L"\"";

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof sa;
    sa.bInheritHandle = TRUE;
    HANDLE out_read = nullptr, out_write = nullptr;
    if (!CreatePipe(&out_read, &out_write, &sa, 0)) return result;
    SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = out_write;
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> buffer(line.begin(), line.end());
    buffer.push_back(L'\0');
    BOOL ok = CreateProcessW(nullptr, buffer.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi);
    CloseHandle(out_write);
    if (!ok) {
        CloseHandle(out_read);
        return result;
    }
    result.started = true;
    char chunk[65536];
    DWORD got = 0;
    std::string raw;
    while (ReadFile(out_read, chunk, sizeof chunk, &got, nullptr) && got > 0) raw.append(chunk, got);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    result.returncode = static_cast<int>(code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(out_read);
    result.out = universal_newlines_text(raw);
    return result;
}

#else

ProcessResult run_process(const std::vector<std::string> &argv, const StopFn &stop, std::size_t max_output,
                          const std::string *input) {
    ProcessResult result;
    if (argv.empty()) return result;
    int out_pipe[2], err_pipe[2], in_pipe[2] = {-1, -1};
    if (pipe(out_pipe) != 0) return result;
    if (pipe(err_pipe) != 0) {
        close(out_pipe[0]);
        close(out_pipe[1]);
        return result;
    }
    if (input && pipe(in_pipe) != 0) {
        for (int fd : {out_pipe[0], out_pipe[1], err_pipe[0], err_pipe[1]}) close(fd);
        return result;
    }
    for (int fd : {out_pipe[0], err_pipe[0]}) fcntl(fd, F_SETFD, FD_CLOEXEC);
    if (input) {
        fcntl(in_pipe[1], F_SETFD, FD_CLOEXEC);
#ifdef F_SETNOSIGPIPE
        fcntl(in_pipe[1], F_SETNOSIGPIPE, 1); /* macOS: a program that stops reading gives EPIPE, not SIGPIPE. */
#endif
    }

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    if (input) {
        posix_spawn_file_actions_adddup2(&actions, in_pipe[0], 0);
        posix_spawn_file_actions_addclose(&actions, in_pipe[0]);
    } else {
        posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    }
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
    if (input) close(in_pipe[0]);
    if (rc != 0) {
        close(out_pipe[0]);
        close(err_pipe[0]);
        if (input) close(in_pipe[1]);
        return result;
    }
    std::thread in_thread;
    if (input) {
        const int fd = in_pipe[1];
        in_thread = std::thread([fd, input] {
            /* SIGPIPE stays blocked in this thread: one raised by a write here is dropped when the thread ends. */
            sigset_t pipe_only;
            sigemptyset(&pipe_only);
            sigaddset(&pipe_only, SIGPIPE);
            pthread_sigmask(SIG_BLOCK, &pipe_only, nullptr);
            std::size_t done = 0;
            while (done < input->size()) {
                const ssize_t n = write(fd, input->data() + done, input->size() - done);
                if (n > 0) done += static_cast<std::size_t>(n);
                else if (n < 0 && errno == EINTR) continue;
                else break;
            }
            close(fd);
        });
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
    if (in_thread.joinable()) in_thread.join();
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    result.started = true;
    if (WIFEXITED(status)) result.exit_code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) result.exit_code = 128 + WTERMSIG(status);
    return result;
}


ShellResult run_shell_capture(const std::string &command) {
    ShellResult result;
    int out_pipe[2];
    if (pipe(out_pipe) != 0) return result;
    fcntl(out_pipe[0], F_SETFD, FD_CLOEXEC);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, out_pipe[1], 1);
    posix_spawn_file_actions_addclose(&actions, out_pipe[1]);
    const char *args[] = {"/bin/sh", "-c", command.c_str(), nullptr};
    pid_t pid = 0;
    int rc = posix_spawn(&pid, "/bin/sh", &actions, nullptr, const_cast<char *const *>(args), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(out_pipe[1]);
    if (rc != 0) {
        close(out_pipe[0]);
        return result;
    }
    std::string raw;
    char chunk[65536];
    for (;;) {
        ssize_t got = read(out_pipe[0], chunk, sizeof chunk);
        if (got > 0) raw.append(chunk, static_cast<std::size_t>(got));
        else if (got == 0 || errno != EINTR) break;
    }
    close(out_pipe[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    result.started = true;
    if (WIFEXITED(status)) result.returncode = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) result.returncode = -WTERMSIG(status);
    result.out = universal_newlines_text(raw);
    return result;
}

#endif

}  // namespace mmrl
