/*
 * Output templates and file name rules, as yt-dlp's -o, --restrict-filenames
 * and --windows-filenames work.
 */
#ifndef MMRL_OUTTMPL_HPP
#define MMRL_OUTTMPL_HPP

#include "value.hpp"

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
};

/*
 * Fills in a template such as "%(title)s [%(id)s].%(ext)s" from info, as
 * yt-dlp's evaluate_outtmpl does. Adds duration_string and resolution when
 * they can be worked out. Throws Error(MMRL_ERR_INVALID_ARGUMENT) for a
 * template yt-dlp would reject.
 */
std::string evaluate_template(std::string_view tmpl, const Value &info, const TemplateOptions &options);

/* yt-dlp's sanitize_filename with its current rules. */
std::string sanitize_filename(std::string_view s, bool restricted);

/* yt-dlp's sanitize_path: Windows rules for each part of a path. Returns s unchanged when windows is false. */
std::string sanitize_path(std::string_view s, bool windows);

/* Python's str() and repr() of a value, as yt-dlp's templates print them. */
std::string python_str(const Value &v);
std::string python_repr(const Value &v);

/* Python's json.dumps(v, ensure_ascii=ensure_ascii, indent=indent or None). */
std::string python_json(const Value &v, bool ensure_ascii = true, int indent = 0);

}  // namespace mmrl

#endif
