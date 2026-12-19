/*
 * Sign-ins as yt-dlp's InfoExtractor does them: _get_login_info,
 * _get_netrc_login_info, _get_tfa_info and _login_hint, with their messages.
 */
#include "login.hpp"

#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <iterator>

#include "fileutil.hpp"
#include "netrc.hpp"
#include "outtmpl.hpp"
#include "process.hpp"

namespace mmrl {

namespace {

const char *const kCookiesHint =
    "See  https://github.com/yt-dlp/yt-dlp/wiki/FAQ#how-do-i-pass-cookies-to-yt-dlp  for how to manually pass cookies";

/* An OSError or a NetrcParseError: yt-dlp warns "Failed to parse .netrc: ..." and goes on without a login. */
struct NetrcFailure {
    std::string message;
};

std::string home_folder() {
#ifdef _WIN32
    if (const char *p = std::getenv("USERPROFILE")) return p;
    const char *drive = std::getenv("HOMEDRIVE"), *path = std::getenv("HOMEPATH");
    if (drive && path) return std::string(drive) + path;
    return "~";
#else
    if (const char *h = std::getenv("HOME")) return h;
    return "~";
#endif
}

std::string join(const std::string &dir, const std::string &name) {
#ifdef _WIN32
    if (!dir.empty() && dir.back() != '/' && dir.back() != '\\' && dir.back() != ':') return dir + "\\" + name;
#else
    if (!dir.empty() && dir.back() != '/') return dir + "/" + name;
#endif
    return dir + name;
}

/* netrc.netrc(file): open(file, encoding="utf-8"). */
std::string read_netrc_file(const std::string &file) {
    std::ifstream in(path_from_utf8(file), std::ios::binary);
    if (!in) {
        std::error_code ec;
        const bool exists = std::filesystem::exists(path_from_utf8(file), ec);
        throw NetrcFailure{os_error(exists ? EACCES : ENOENT, file).text};
    }
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return universal_newlines(raw);
}

}  // namespace

std::string login_hint(const std::string &method, const std::optional<std::string> &netrc_machine) {
    const std::string password_hint = "--username and --password, --netrc-cmd, or --netrc (" + netrc_machine.value_or("None") +
                                      ") to provide account credentials";
    if (method == "none") return "";
    if (method == "password") return "Use " + password_hint;
    if (method == "cookies") return std::string("Use --cookies-from-browser or --cookies for the authentication. ") + kCookiesHint;
    if (method == "session_cookies") {
        return std::string("Use --cookies for the authentication (--cookies-from-browser might not work). ") + kCookiesHint;
    }
    if (method == "any") return "Use --cookies, --cookies-from-browser, " + password_hint + ". " + kCookiesHint;
    /* The default: "any" if the adapter can sign in, else "cookies". */
    return login_hint(netrc_machine ? "any" : "cookies", netrc_machine);
}

bool valid_netrc_machine(const std::string &machine) {
    if (machine.empty() || machine[0] == '-' || machine[0] == '_') return false;
    for (char c : machine) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_';
        if (!ok) return false;
    }
    return true;
}

LoginInfo netrc_login_info(const LoginSettings &settings, const std::string &machine, const std::string &adapter,
                           const LogSink &log) {
    if (machine.empty()) throw Error(MMRL_ERR_ADAPTER, "Missing netrc_machine and " + adapter + "'s netrc_machine");
    if (!valid_netrc_machine(machine)) {
        throw Error(MMRL_ERR_ADAPTER, "Invalid netrc machine: " + python_repr(Value::string(machine)));
    }
    std::optional<NetrcEntry> info;
    try {
        if (settings.netrc_command && !settings.netrc_command->empty()) {
            std::string cmd = *settings.netrc_command;
            for (std::size_t pos = 0; (pos = cmd.find("{}", pos)) != std::string::npos; pos += machine.size()) {
                cmd.replace(pos, 2, machine);
            }
            log(MMRL_LOG_INFO, "[" + adapter + "] Executing command: " + cmd);
            ShellResult run = run_shell_capture(cmd);
            if (!run.started) throw NetrcFailure{os_error(ENOENT, "/bin/sh").text};
            if (run.returncode != 0) throw NetrcFailure{"Command returned error code " + std::to_string(run.returncode)};
            info = Netrc(run.out, "-").authenticators(machine);
        } else if (settings.use_netrc) {
            /* compat_expanduser(netrc_location or '~'). */
            std::string file = settings.netrc_location && !settings.netrc_location->empty() ? *settings.netrc_location
                                                                                              : std::string("~");
            if (file == "~" || file.compare(0, 2, "~/") == 0
#ifdef _WIN32
                || file.compare(0, 2, "~\\") == 0
#endif
            ) {
                file = home_folder() + file.substr(1);
            }
            if (is_directory(file)) file = join(file, ".netrc");
            info = Netrc(read_netrc_file(file), file).authenticators(machine);
        } else {
            return {};
        }
    } catch (const NetrcParseError &e) {
        log(MMRL_LOG_WARNING, "[" + adapter + "] Failed to parse .netrc: " + e.what());
        return {};
    } catch (const NetrcFailure &e) {
        log(MMRL_LOG_WARNING, "[" + adapter + "] Failed to parse .netrc: " + e.message);
        return {};
    }
    if (!info) {
        log(MMRL_LOG_INFO, "[" + adapter + "] No authenticators for " + machine);
        return {};
    }
    log(MMRL_LOG_DEBUG, "[" + adapter + "] Using netrc for " + machine + " authentication");
    LoginInfo out;
    out.username = info->login;
    out.password = info->password;
    return out;
}

LoginInfo login_info(const LoginSettings &settings, const std::optional<std::string> &machine, const std::string &adapter,
                     const LogSink &log) {
    if (settings.username) {
        LoginInfo out;
        out.username = settings.username;
        out.password = settings.password;
        return out;
    }
    if (!machine) throw Error(MMRL_ERR_ADAPTER, "Missing netrc_machine and " + adapter + "'s netrc_machine");
    return netrc_login_info(settings, *machine, adapter, log);
}

std::string twofactor_code(const LoginSettings &settings, const std::string &note) {
    if (settings.twofactor) return *settings.twofactor;
    const std::string prompt = "Type " + note + " and press [Return]: ";
    if (!settings.prompt) throw Error(MMRL_ERR_ADAPTER, "cannot ask for the " + note + ": no prompt was given to mmrl_set_login");
    std::string answer(4096, '\0');
    const mmrl_status status = settings.prompt(settings.prompt_user_data, prompt.c_str(), &answer[0], answer.size());
    if (status != MMRL_OK) throw Error(MMRL_ERR_ADAPTER, "the " + note + " was not given");
    answer.resize(std::char_traits<char>::length(answer.c_str()));
    return answer;
}

}  // namespace mmrl
