/*
 * mmrl: the command-line program. It takes yt-dlp's options and
 * configuration files.
 */
#include "cli.hpp"
#include "run.hpp"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <iostream>
#include <memory>
#include <random>
#include <thread>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#ifndef _WIN32
// Declared at file scope so it names the C library's own variable.
extern "C" char **environ;
#endif

namespace fs = std::filesystem;

namespace {

std::vector<std::string> arguments(int argc, char **argv) {
    std::vector<std::string> out;
#ifdef _WIN32
    (void)argc;
    (void)argv;
    int n = 0;
    LPWSTR *wide = CommandLineToArgvW(GetCommandLineW(), &n);
    for (int i = 1; wide && i < n; ++i) {
        int len = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
        std::string s(static_cast<std::size_t>(len > 0 ? len - 1 : 0), '\0');
        if (len > 1) WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, s.data(), len, nullptr, nullptr);
        out.push_back(s);
    }
    if (wide) LocalFree(wide);
#else
    for (int i = 1; i < argc; ++i) out.emplace_back(argv[i]);
#endif
    return out;
}

int terminal_width() {
    if (const char *c = std::getenv("COLUMNS")) {
        int n = std::atoi(c);
        if (n > 0) return n;
    }
#ifdef _WIN32
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info)) return info.srWindow.Right - info.srWindow.Left + 1;
#else
    winsize ws{};
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) return ws.ws_col;
#endif
    return 80;
}

/*
 * yt-dlp's supports_terminal_sequences: a terminal that takes escape codes
 * (colors, and progress lines with "\r" and ESC[K). On Windows the console is
 * asked to read them first.
 */
bool takes_terminal_codes(bool err, const mmrl::cli::Environment &env) {
#ifdef _WIN32
    (void)env;
    HANDLE h = GetStdHandle(err ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (!GetConsoleMode(h, &mode)) return false;
    return SetConsoleMode(h, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
#else
    std::optional<std::string> term = env.getenv("TERM");
    if (!term || term->empty()) return false;
    return isatty(err ? STDERR_FILENO : STDOUT_FILENO) != 0;
#endif
}

/* An empty directory that is removed when the run ends, for a build with no adapters beside it. */
struct EmptyDir {
    std::string path;
    EmptyDir() {
        std::error_code ec;
        std::random_device rd;
        for (int i = 0; i < 8 && path.empty(); ++i) {
            fs::path p = fs::temp_directory_path(ec) / ("mmrl-adapters-" + std::to_string(rd()));
            if (!ec && fs::create_directory(p, ec)) path = p.u8string();
        }
    }
    ~EmptyDir() {
        std::error_code ec;
        if (!path.empty()) fs::remove(fs::u8path(path), ec);
    }
};

}  // namespace

namespace {

#ifndef _WIN32

/*
 * --bidi-workaround as yt-dlp does it: bidiv, or else fribidi, reads each
 * message on its standard input and writes it to a pseudo-terminal, which
 * the message is read back from, a line at a time.
 */
class BidiFilter {
public:
    static std::shared_ptr<BidiFilter> start(int width) {
        int master = posix_openpt(O_RDWR | O_NOCTTY);
        if (master < 0) return nullptr;
        auto filter = std::shared_ptr<BidiFilter>(new BidiFilter);
        filter->master_ = master;
        if (grantpt(master) != 0 || unlockpt(master) != 0) return nullptr;
        const char *name = ptsname(master);
        if (!name) return nullptr;
        const int slave = open(name, O_RDWR | O_NOCTTY);
        if (slave < 0) return nullptr;
        int in[2];
        if (pipe(in) != 0) {
            close(slave);
            return nullptr;
        }
        const std::string w = std::to_string(width);
        const std::vector<std::vector<std::string>> programs{{"bidiv", "-w", w}, {"fribidi", "-c", "UTF-8", "-w", w}};
        for (const auto &argv : programs) {
            posix_spawn_file_actions_t actions;
            posix_spawn_file_actions_init(&actions);
            posix_spawn_file_actions_adddup2(&actions, in[0], STDIN_FILENO);
            posix_spawn_file_actions_adddup2(&actions, slave, STDOUT_FILENO);
            posix_spawn_file_actions_addclose(&actions, in[1]);
            posix_spawn_file_actions_addclose(&actions, master);
            std::vector<char *> args;
            for (const auto &a : argv) args.push_back(const_cast<char *>(a.c_str()));
            args.push_back(nullptr);
            pid_t pid = 0;
            const int rc = posix_spawnp(&pid, args[0], &actions, nullptr, args.data(), environ);
            posix_spawn_file_actions_destroy(&actions);
            if (rc == 0) {
                filter->pid_ = pid;
                break;
            }
        }
        close(in[0]);
        close(slave);
        if (filter->pid_ <= 0) {
            close(in[1]);
            return nullptr;
        }
        filter->in_ = in[1];
        return filter;
    }

    ~BidiFilter() {
        if (in_ >= 0) close(in_);
        if (pid_ > 0) {
            int status = 0;
            waitpid(pid_, &status, 0);
        }
        if (master_ >= 0) close(master_);
    }

    std::string operator()(const std::string &message) {
        const std::string text = message + "\n";
        for (std::size_t done = 0; done < text.size();) {
            const ssize_t n = write(in_, text.data() + done, text.size() - done);
            if (n <= 0) return message;
            done += static_cast<std::size_t>(n);
        }
        /* As many lines back as went in. */
        std::size_t lines = 1;
        for (char c : message) lines += c == '\n';
        std::string res;
        while (lines) {
            char c;
            const ssize_t n = read(master_, &c, 1);
            if (n <= 0) break;
            res += c;
            if (c == '\n') --lines;
        }
        if (!res.empty()) res.pop_back();
        return res;
    }

private:
    BidiFilter() = default;
    int master_ = -1;
    int in_ = -1;
    pid_t pid_ = -1;
};
#endif

/* --wait-for-video: waits, returning early with true when Ctrl+C is pressed. */
#ifdef _WIN32
std::atomic<bool> g_ctrl_c{false};

BOOL WINAPI on_ctrl_c(DWORD type) {
    if (type != CTRL_C_EVENT) return FALSE;
    g_ctrl_c = true;
    return TRUE;
}

bool wait_or_ctrl_c(double seconds) {
    g_ctrl_c = false;
    SetConsoleCtrlHandler(on_ctrl_c, TRUE);
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (!g_ctrl_c && std::chrono::steady_clock::now() < end) Sleep(50);
    SetConsoleCtrlHandler(on_ctrl_c, FALSE);
    return g_ctrl_c;
}
#else
volatile std::sig_atomic_t g_ctrl_c = 0;

void on_ctrl_c(int) { g_ctrl_c = 1; }

bool wait_or_ctrl_c(double seconds) {
    struct sigaction action = {}, old = {};
    action.sa_handler = on_ctrl_c;
    sigemptyset(&action.sa_mask);
    g_ctrl_c = 0;
    sigaction(SIGINT, &action, &old);
    struct timespec left;
    left.tv_sec = static_cast<time_t>(seconds);
    left.tv_nsec = static_cast<long>((seconds - static_cast<double>(left.tv_sec)) * 1e9);
    struct timespec rest;
    while (!g_ctrl_c && nanosleep(&left, &rest) == -1 && errno == EINTR) left = rest;
    sigaction(SIGINT, &old, nullptr);
    return g_ctrl_c != 0;
}
#endif

/* The terminal, the clock and the shell, for a run. */
void set_up_io(mmrl::cli::RunIo &io, const mmrl::cli::Environment &env) {
    io.out = [](const std::string &s) {
        std::fwrite(s.data(), 1, s.size(), stdout);
        std::fflush(stdout);
    };
    io.err = [](const std::string &s) {
        std::fflush(stdout);
        std::fwrite(s.data(), 1, s.size(), stderr);
        std::fflush(stderr);
    };
    io.out_tty = takes_terminal_codes(false, env);
    io.err_tty = takes_terminal_codes(true, env);
    io.getenv = env.getenv;
    io.sleep = [](double seconds) { std::this_thread::sleep_for(std::chrono::duration<double>(seconds)); };
    auto engine = std::make_shared<std::mt19937_64>(std::random_device{}());
    io.random = [engine] { return std::uniform_real_distribution<double>(0.0, 1.0)(*engine); };
    io.read_line = []() -> std::optional<std::string> {
        std::string line;
        if (!std::getline(std::cin, line)) return std::nullopt;
        return line;
    };
    io.now = [] { return static_cast<long long>(std::time(nullptr)); };
    io.clock = [] {
        return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
    };
    io.wait = wait_or_ctrl_c;
    io.shell = [](const std::string &command) {
        std::fflush(stdout);
        std::fflush(stderr);
#ifdef _WIN32
        int n = MultiByteToWideChar(CP_UTF8, 0, command.c_str(), -1, nullptr, 0);
        std::wstring wide(n > 0 ? static_cast<std::size_t>(n) : 1, L'\0');
        if (n > 0) MultiByteToWideChar(CP_UTF8, 0, command.c_str(), -1, &wide[0], n);
        return _wsystem(wide.c_str());
#else
        int status = std::system(command.c_str());
        if (status == -1) return 127;
        if (WIFEXITED(status)) return WEXITSTATUS(status);
        if (WIFSIGNALED(status)) return -WTERMSIG(status);
        return status;
#endif
    };
#ifndef _WIN32
    io.start_bidi = []() -> std::function<std::string(const std::string &)> {
        std::shared_ptr<BidiFilter> filter = BidiFilter::start(terminal_width());
        if (!filter) return nullptr;
        return [filter](const std::string &message) { return (*filter)(message); };
    };
#endif
#ifdef _WIN32
    io.set_console_title = [](const std::string &title) {
        if (!GetConsoleWindow()) return;
        int n = MultiByteToWideChar(CP_UTF8, 0, title.c_str(), -1, nullptr, 0);
        if (n <= 0) return;
        std::wstring wide(static_cast<std::size_t>(n), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, title.c_str(), -1, &wide[0], n);
        SetConsoleTitleW(wide.c_str());
    };
#endif
}

int run(const mmrl::cli::ParsedOptions &r, const mmrl::cli::Environment &env) {
    using namespace mmrl::cli;
    RunContext ctx;
    std::unique_ptr<EmptyDir> empty;
    if (std::optional<std::string> dir = env.getenv("MMRL_ADAPTER_DIR"); dir && !dir->empty()) {
        std::error_code ec;
        fs::path p = fs::absolute(fs::u8path(*dir), ec);
        ctx.adapter_dir = ec ? *dir : p.u8string();
    } else {
        fs::path p = fs::u8path(env.executable_dir) / "adapters";
        std::error_code ec;
        if (fs::is_directory(p, ec)) {
            ctx.adapter_dir = p.u8string();
        } else {
            empty = std::make_unique<EmptyDir>();
            ctx.adapter_dir = empty->path;
        }
    }
    set_up_io(ctx.io, env);
    ctx.io.get_password = env.get_password;
    return run_downloads(r, ctx);
}

}  // namespace

int main(int argc, char **argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    using namespace mmrl::cli;
    auto parser = make_parser();
    Environment env = Environment::system(argc > 0 ? argv[0] : "mmrl");
    try {
        ParsedOptions r = parse_options(*parser, arguments(argc, argv), false, env);
        if (!r.debug_text.empty()) std::cerr << r.debug_text;
        if (r.print_version) {
            std::cout << parser->version << "\n";
            return 0;
        }
        if (r.print_help) {
            std::cout << parser->format_help(terminal_width());
            return 0;
        }
        if (r.urls.empty() && !r.rm_cache_dir) {
            RunContext ctx;
            set_up_io(ctx.io, env);
            report_startup_messages(r, ctx);
            /* yt-dlp's main() puts a blank line before a usage error. */
            std::cerr << "\n" << parser->usage_error("You must provide at least one URL.\nType mmrl --help to see a list of all options.");
            return 2;
        }
        return run(r, env);
    } catch (const UsageError &e) {
        std::cerr << "\n" << e.message;
        return 2;
    } catch (const ExitRequest &e) {
        std::cerr << e.message << "\n";
        return e.status;
    }
}
