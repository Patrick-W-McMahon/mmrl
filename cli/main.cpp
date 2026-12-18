/*
 * mmrl: the command-line program. It takes yt-dlp's options and
 * configuration files.
 */
#include "cli.hpp"
#include "run.hpp"

#include <chrono>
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
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>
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

bool stdout_is_terminal() {
#ifdef _WIN32
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (!GetConsoleMode(h, &mode)) return false;
    /* Progress lines use "\r" and ESC[K, as yt-dlp's do. */
    return SetConsoleMode(h, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
#else
    return isatty(STDOUT_FILENO) != 0;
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
    ctx.io.out = [](const std::string &s) {
        std::fwrite(s.data(), 1, s.size(), stdout);
        std::fflush(stdout);
    };
    ctx.io.err = [](const std::string &s) {
        std::fflush(stdout);
        std::fwrite(s.data(), 1, s.size(), stderr);
        std::fflush(stderr);
    };
    ctx.io.out_tty = stdout_is_terminal();
    ctx.io.sleep = [](double seconds) { std::this_thread::sleep_for(std::chrono::duration<double>(seconds)); };
    auto engine = std::make_shared<std::mt19937_64>(std::random_device{}());
    ctx.io.random = [engine] { return std::uniform_real_distribution<double>(0.0, 1.0)(*engine); };
    ctx.io.read_line = []() -> std::optional<std::string> {
        std::string line;
        if (!std::getline(std::cin, line)) return std::nullopt;
        return line;
    };
    ctx.io.now = [] { return static_cast<long long>(std::time(nullptr)); };
    ctx.io.shell = [](const std::string &command) {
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
        for (const auto &w : r.deprecations) std::cerr << "DeprecationWarning: " << w << "\n";
        for (const auto &w : r.warnings) std::cerr << "WARNING: " << w << "\n";
        if (r.urls.empty()) {
            std::cerr << parser->usage_error("You must provide at least one URL.\nType mmrl --help to see a list of all options.");
            return 2;
        }
        return run(r, env);
    } catch (const UsageError &e) {
        std::cerr << e.message;
        return 2;
    } catch (const ExitRequest &e) {
        std::cerr << e.message << "\n";
        return e.status;
    }
}
