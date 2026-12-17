/*
 * yt-dlp's MetadataParser postprocessor: --parse-metadata and
 * --replace-in-metadata.
 */
#ifndef MMRL_METADATA_HPP
#define MMRL_METADATA_HPP

#include <functional>
#include <string>
#include <vector>

#include "value.hpp"

namespace mmrl {

/* The stages yt-dlp runs postprocessors at (POSTPROCESS_WHEN). */
extern const char *const kPostprocessWhen[8];

struct MetadataAction {
    enum class Kind { Interpret, Replace };
    Kind kind = Kind::Interpret;
    std::string when = "pre_process";
    /* Interpret: from (a field or an output template) and to (a format or a regex).
       Replace: field, regex and replacement. */
    std::string a, b, c;
};

/* "[WHEN:]FROM:TO", as --parse-metadata takes it. Throws Error(MMRL_ERR_INVALID_ARGUMENT). */
MetadataAction parse_metadata_option(const std::string &value);
/* "[WHEN:]FIELDS", REGEX and REPLACE, as --replace-in-metadata takes them: one action per field. */
std::vector<MetadataAction> replace_in_metadata_option(const std::string &fields, const std::string &regex,
                                                       const std::string &replace);

/* MetadataParserPP's helpers. */
std::string metadata_field_to_template(const std::string &tmpl);
std::string metadata_format_to_regex(const std::string &fmt);

enum class MetadataLog { Info, Warning, Debug };
using MetadataLogger = std::function<void(MetadataLog, const std::string &)>;

/* Runs the actions whose when is the given stage, in order, on info. */
void run_metadata_actions(const std::vector<MetadataAction> &actions, const std::string &when, Value &info,
                          const MetadataLogger &log, const std::string &na_placeholder = "NA");

}  // namespace mmrl

#endif
