#ifndef MMRL_PYCONV_HPP
#define MMRL_PYCONV_HPP

#include <optional>
#include <string>
#include <string_view>

/*
 * Python's int() and float() on text, as yt-dlp's int_or_none and
 * float_or_none rely on them: surrounding whitespace, a sign, '_' between
 * digits and digits of any script. A whole number that needs more than 64
 * bits is not read.
 */
namespace mmrl {
namespace py {

/* The value of a decimal digit of any script, or -1. */
int digit_value(char32_t c);

/* str.strip(), str.lstrip() and str.rstrip() with no argument. */
std::u32string_view strip(std::u32string_view s);
std::u32string_view rstrip(std::u32string_view s);

/* int(text, base); base 0 reads a 0x, 0o or 0b prefix as Python does. */
std::optional<long long> to_int(std::u32string_view text, int base = 10);
std::optional<long long> to_int(std::string_view utf8, int base = 10);

/* float(text). */
std::optional<double> to_float(std::u32string_view text);
std::optional<double> to_float(std::string_view utf8);

}  // namespace py
}  // namespace mmrl

#endif
