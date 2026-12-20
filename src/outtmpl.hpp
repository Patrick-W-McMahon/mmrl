/*
 * Output templates and file name rules, as yt-dlp's -o, --restrict-filenames
 * and --windows-filenames work.
 */
#ifndef MMRL_OUTTMPL_HPP
#define MMRL_OUTTMPL_HPP

#include "value.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace mmrl {

struct TemplateOptions {
    bool sanitize = true;            /* Field values become safe file name parts. */
    bool restrict_filenames = false; /* --restrict-filenames: ASCII only, no spaces or "&". */
    bool windows_filenames = false;  /* --windows-filenames: Windows rules on every system. Always on for Windows builds. */
    bool no_windows_filenames = false; /* --no-windows-filenames: only "/" is replaced (not on Windows). */
    std::string na_placeholder = "NA";
    int autonumber_size = 5;
    /*
     * yt-dlp's check of an --exec command: a field must use %d, %i, %f or %q
     * and a default must hold no shell characters, or evaluate_template throws
     * Error(MMRL_ERR_INVALID_ARGUMENT) with yt-dlp's message.
     */
    bool exec_check = false;
};

/*
 * Fills in a template such as "%(title)s [%(id)s].%(ext)s" from info, as
 * yt-dlp's evaluate_outtmpl does. Adds duration_string and resolution when
 * they can be worked out. Throws Error(MMRL_ERR_INVALID_ARGUMENT) for a
 * template yt-dlp would reject.
 */
std::string evaluate_template(std::string_view tmpl, const Value &info, const TemplateOptions &options);

/* Whether the template names any field, as %(key)s does (an --exec command without one gets the file path). */
bool template_has_fields(std::string_view tmpl);

/* One argument quoted for the system shell, as yt-dlp's shell_quote(..., shell=True) and %(...)q do. */
std::string shell_quote_arg(const std::string &s);

/* yt-dlp's sanitize_filename with its current rules. */
std::string sanitize_filename(std::string_view s, bool restricted);

/* yt-dlp's sanitize_path: Windows rules for each part of a path. Returns s unchanged when windows is false. */
std::string sanitize_path(std::string_view s, bool windows);

/* Python's str() and repr() of a value, as yt-dlp's templates print them. */
std::string python_str(const Value &v);
std::string python_repr(const Value &v);

/* yt-dlp's strftime_or_none: a timestamp, or a "YYYYMMDD" date, written with format; nothing where yt-dlp gives None. */
std::optional<std::string> strftime_or_none(const Value &v, const std::string &format);

/* Python's json.dumps(v, ensure_ascii=ensure_ascii, indent=indent or None). */
std::string python_json(const Value &v, bool ensure_ascii = true, int indent = 0);

}  // namespace mmrl

#endif
