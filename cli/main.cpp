/*
 * mmrl: the command-line program. It takes yt-dlp's options and
 * configuration files.
 */
#include "cli.hpp"

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#else
#include <sys/ioctl.h>
#include <unistd.h>
#endif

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
        std::cerr << "ERROR: mmrl reads these options, but downloading from the command line is not ready yet\n";
        return 1;
    } catch (const UsageError &e) {
        std::cerr << e.message;
        return 2;
    } catch (const ExitRequest &e) {
        std::cerr << e.message << "\n";
        return e.status;
    }
}
