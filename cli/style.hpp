/*
 * Colors and other terminal codes in the CLI's output, as yt-dlp writes them:
 * when each stream gets colors (--color), how a piece of text is colored, and
 * the codes that set the console window's title (--console-title).
 */
#ifndef MMRL_CLI_STYLE_HPP
#define MMRL_CLI_STYLE_HPP

#include <optional>
#include <string>

namespace mmrl::cli {

/* Whether one output stream gets colors. NoColor: no colors, but terminal codes are still written (yt-dlp's "no_color"). */
enum class ColorAllow { Off, NoColor, On };

/*
 * The policy for one stream from --color: "always", "auto", "auto-tty",
 * "never", "no_color" or "no_color-tty". terminal is whether the stream is a
 * terminal that takes escape codes; term is $TERM and no_color whether
 * $NO_COLOR is set to something.
 */
ColorAllow color_allow(const std::string &policy, bool terminal, const std::optional<std::string> &term, bool no_color);

/*
 * yt-dlp's format_text: text in a format such as "red", "light blue",
 * "bold white" or "yellow on light black". An empty format leaves the text as
 * it is. Throws std::invalid_argument for a format it can't read.
 */
std::string format_text(const std::string &text, const std::string &format);

/* The text with its color codes (ESC [ ... m) taken out. */
std::string remove_terminal_sequences(const std::string &text);

/* The colors yt-dlp gives each kind of text. */
namespace styles {
inline constexpr const char *headers = "yellow";
inline constexpr const char *emphasis = "light blue";
inline constexpr const char *filename = "green";
inline constexpr const char *id = "green";
inline constexpr const char *delim = "blue";
inline constexpr const char *error = "red";
inline constexpr const char *bad_format = "light red";
inline constexpr const char *warning = "yellow";
inline constexpr const char *suppress = "light black";
} // namespace styles

/* The encodings --encoding can name that mmrl writes: others are written as UTF-8. */
enum class OutputEncoding { Utf8, Ascii, Latin1, Cp1252 };

/* The encoding a name stands for, spelled as Python's codecs take it ("utf-8", "ASCII", "latin_1", "windows-1252"), or nullopt. */
std::optional<OutputEncoding> output_encoding(const std::string &name);

/* UTF-8 text in an encoding, leaving out what it can't write (Python's errors="ignore"). */
std::string encode_text(const std::string &utf8, OutputEncoding encoding);

/* Whether the encoding can write all of the text. */
bool can_encode(const std::string &utf8, OutputEncoding encoding);

/* How text is written to one stream: yt-dlp's _format_text for it. */
struct TextStyle {
    ColorAllow allow = ColorAllow::Off;
    /* The stream's encoding (--encoding). */
    OutputEncoding encoding = OutputEncoding::Utf8;

    /*
     * The text colored when colors are on. Without colors, fallback (when
     * given) takes its place. With test_encoding, fallback also takes its place
     * when the stream can't write the text.
     */
    std::string operator()(const std::string &text, const char *format, const std::optional<std::string> &fallback = std::nullopt,
                           bool test_encoding = false) const;
};

} // namespace mmrl::cli

#endif
