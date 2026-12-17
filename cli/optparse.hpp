/*
 * The command line parser behind `mmrl`. It follows the rules of yt-dlp's
 * parser (Python's optparse with yt-dlp's changes), so command lines and
 * configuration files written for yt-dlp mean the same thing here:
 *
 *  - a long option may be shortened to any prefix that names one option;
 *  - "--opt=value", "-fVALUE" and grouped short options ("-xk") work;
 *  - options and URLs may be mixed, and "--" ends the options;
 *  - integers take 0x, 0b and leading-0 (octal) forms, as Python's do.
 */
#ifndef MMRL_CLI_OPTPARSE_HPP
#define MMRL_CLI_OPTPARSE_HPP

#include "value.hpp"

#include <map>
#include <memory>
#include "shlex.hpp"

#include <string>
#include <utility>
#include <vector>

namespace mmrl::cli {

/* A parse failure. message is the whole text to print: the usage line, a
   blank line and "mmrl: error: ...". The exit status is 2. */
struct UsageError {
    std::string message;
};

/* What an option does with its value. */
enum class Act {
    StoreTrue,
    StoreFalse,
    StoreConst,
    Store,
    Append,
    Version,        /* Prints the version and exits. */
    List,           /* Comma-separated values added to a list. */
    Set,            /* Comma-separated names added to or taken from a set. */
    Dict,           /* "KEY:VALUE" into a dictionary. */
    Alias,          /* --alias: defines a new option. */
    AliasUse,       /* An option --alias defined. */
    Preset,         /* -t: a predefined alias. */
    WriteThumbnail, /* --write-thumbnail: value or true. */
    Deprecated,     /* Accepted, noted and otherwise ignored. */
};

enum class Kind { String, Int, Float, Choice };

struct Option {
    std::vector<std::string> shorts, longs;
    Act act = Act::StoreTrue;
    std::string dest;
    Kind kind = Kind::String;
    int nargs = 1;
    bool has_value = false; /* Takes an argument. */
    Value konst;
    std::vector<std::string> choices;
    std::string metavar, help;
    bool hidden = false;
    int group = 0;

    /* List: append (1), replace (0) or prepend (-1); split on commas or take the whole value. */
    int list_append = 1;
    bool list_split = true;
    bool list_postprocessor = false; /* --use-postprocessor's NAME:ARGS form. */

    /* Set. */
    std::vector<std::string> set_allowed;
    std::vector<std::pair<std::string, std::vector<std::string>>> set_aliases;

    /* Dict. */
    std::string dict_keys = "[\\w-]+";
    std::vector<std::string> dict_default;
    enum class DictProcess { None, Strip, Split, ExtractorArgs } dict_process = DictProcess::None;
    bool dict_multiple = true;
    bool dict_append = false;

    /* AliasUse. */
    std::string alias_template;

    std::string first_name() const { return longs.empty() ? shorts.front() : longs.front(); }

    /* Builder helpers. */
    Option &meta(std::string m) { metavar = std::move(m); return *this; }
    Option &describe(std::string h) { help = std::move(h); return *this; }
    Option &hide() { hidden = true; return *this; }
    Option &integer() { kind = Kind::Int; return *this; }
    Option &floating() { kind = Kind::Float; return *this; }
    Option &one_of(std::vector<std::string> c) { kind = Kind::Choice; choices = std::move(c); return *this; }
    Option &args(int n) { nargs = n; return *this; }
    Option &constant(Value v) { konst = std::move(v); return *this; }
};

struct ParseResult {
    Value values;                  /* dest -> value, every dest present. */
    std::vector<std::string> args; /* What was not an option. */
};

class Parser {
public:
    Parser();

    std::string prog = "mmrl";
    std::string version;

    /* Starts a new group for the options added after it. */
    void group(std::string title);
    /* Adds an option. Names starting "--" are long; others are short. A name
       an earlier option has is taken from it (yt-dlp's "resolve"). */
    Option &add(std::vector<std::string> names, Act act, std::string dest = {});
    /* The starting value of dest. Dests without one start as null. */
    void set_default(const std::string &dest, Value v);

    /* Parses as yt-dlp's parse_known_args does: unknown options are kept
       with the other arguments. Throws UsageError for anything else wrong. */
    ParseResult parse_known(std::vector<std::string> args);
    /* Parses as optparse's parse_args does: an unknown option is an error. */
    ParseResult parse(std::vector<std::string> args);

    /* "Usage: mmrl [OPTIONS] URL [URL...]\n\nmmrl: error: MSG\n". */
    std::string usage_error(const std::string &msg) const;
    std::string usage() const;
    std::string format_help(int width = 80) const;

    const std::vector<std::unique_ptr<Option>> &options() const { return options_; }
    const Value &defaults() const { return defaults_; }

    /* Set when --version was seen: the parse stops and the caller prints the version. */
    struct VersionRequested {};

private:
    struct Group {
        std::string title;
        std::string description;
    };
    std::vector<Group> groups_;
    std::vector<std::unique_ptr<Option>> options_;
    std::map<std::string, Option *> long_opt_, short_opt_;
    Value defaults_ = Value::object();
    std::map<std::string, int> alias_count_; /* Shared by every parse, as yt-dlp's is. */
    int alias_group_ = -1;

    ParseResult run(std::vector<std::string> args, bool known);
    std::string match_long(const std::string &opt) const;
    void process_long(std::vector<std::string> &rargs, Value &values, bool known, std::vector<std::string> &largs);
    void process_short(std::vector<std::string> &rargs, Value &values, bool known, std::vector<std::string> &largs);
    void take(Option &option, const std::string &opt, std::vector<std::string> value, bool has_value, Value &values,
              std::vector<std::string> &rargs);
    Value convert(const Option &option, const std::string &opt, const std::string &value) const;
    void define_alias(const std::string &opt, const std::string &aliases, const std::string &opts);
    void remove_names(const std::vector<std::string> &names);
};

using mmrl::shlex_split;
using mmrl::shlex_quote;

}  // namespace mmrl::cli

#endif
