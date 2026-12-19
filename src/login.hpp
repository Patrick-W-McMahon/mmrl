/* Sign-ins as yt-dlp's extractors do them (login.cpp). */
#ifndef MMRL_LOGIN_HPP
#define MMRL_LOGIN_HPP

#include <optional>
#include <string>

#include "internal.hpp"

namespace mmrl {

struct LoginInfo {
    std::optional<std::string> username;
    std::optional<std::string> password;
};

/* _login_hint(method): method is "any", "password", "cookies", "session_cookies", "none" or "" for the default. */
std::string login_hint(const std::string &method, const std::optional<std::string> &netrc_machine);

/* The characters yt-dlp allows in a netrc machine name. */
bool valid_netrc_machine(const std::string &machine);

/*
 * _get_login_info: the username and password given, or else the login that
 * netrc_command prints or the .netrc file holds for machine. Messages go to
 * log as "[adapter] ...". Throws Error for a missing or invalid machine.
 */
LoginInfo login_info(const LoginSettings &settings, const std::optional<std::string> &machine, const std::string &adapter,
                     const LogSink &log);

/* _get_netrc_login_info alone. */
LoginInfo netrc_login_info(const LoginSettings &settings, const std::string &machine, const std::string &adapter,
                           const LogSink &log);

/* _get_tfa_info: the twofactor option, or the prompt's answer. Throws Error. */
std::string twofactor_code(const LoginSettings &settings, const std::string &note);

}  // namespace mmrl

#endif
