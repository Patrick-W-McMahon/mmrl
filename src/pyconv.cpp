#include "pyconv.hpp"

#include <charconv>
#include <cmath>
#include <limits>
#include <system_error>

#include "regex.hpp"

namespace mmrl {
namespace py {

namespace rx = mmrl::regex;

int digit_value(char32_t c) {
    if (c >= U'0' && c <= U'9') return static_cast<int>(c - U'0');
    if (c < 0x80 || !rx::is_unicode_digit(c)) return -1;
    /* Each script's digits are runs of ten, from zero to nine. */
    char32_t start = c;
    while (start > 0 && rx::is_unicode_digit(start - 1)) --start;
    return static_cast<int>((c - start) % 10);
}

std::u32string_view strip(std::u32string_view s) {
    while (!s.empty() && rx::is_unicode_space(s.front())) s.remove_prefix(1);
    return rstrip(s);
}

std::u32string_view rstrip(std::u32string_view s) {
    while (!s.empty() && rx::is_unicode_space(s.back())) s.remove_suffix(1);
    return s;
}

static std::u32string decode(std::string_view utf8) { return rx::Text::from_utf8(utf8).chars; }

std::optional<long long> to_int(std::u32string_view text, int base) {
    if (base != 0 && (base < 2 || base > 36)) return std::nullopt;
    std::u32string_view s = strip(text);
    bool negative = false;
    if (!s.empty() && (s.front() == U'+' || s.front() == U'-')) {
        negative = s.front() == U'-';
        s.remove_prefix(1);
    }
    auto lower = [](char32_t c) { return c >= U'A' && c <= U'Z' ? c + 32 : c; };
    bool prefixed = false;
    if (s.size() >= 2 && s[0] == U'0') {
        char32_t p = lower(s[1]);
        int prefix_base = p == U'x' ? 16 : p == U'o' ? 8 : p == U'b' ? 2 : 0;
        if (prefix_base && (base == 0 || base == prefix_base)) {
            base = prefix_base;
            prefixed = true;
            s.remove_prefix(2);
            if (!s.empty() && s.front() == U'_') s.remove_prefix(1);
        }
    }
    bool decimal_auto = base == 0;
    if (base == 0) base = 10;
    if (s.empty()) return std::nullopt;
    unsigned long long value = 0;
    const unsigned long long limit = negative ? 9223372036854775808ULL : 9223372036854775807ULL;
    bool previous_digit = false, nonzero = false, leading_zero = false;
    std::size_t digits = 0;
    for (char32_t c : s) {
        if (c == U'_') {
            if (!previous_digit) return std::nullopt;
            previous_digit = false;
            continue;
        }
        int d = digit_value(c);
        if (d < 0) {
            char32_t l = lower(c);
            if (l >= U'a' && l <= U'z') d = static_cast<int>(l - U'a') + 10;
        }
        if (d < 0 || d >= base) return std::nullopt;
        if (digits == 0 && d == 0) leading_zero = true;
        if (d) nonzero = true;
        ++digits;
        previous_digit = true;
        if (value > (limit - static_cast<unsigned long long>(d)) / static_cast<unsigned long long>(base)) return std::nullopt;
        value = value * static_cast<unsigned long long>(base) + static_cast<unsigned long long>(d);
    }
    if (!previous_digit) return std::nullopt;
    /* int("010", 0) is refused: a leading zero would read as octal. */
    if (decimal_auto && !prefixed && leading_zero && nonzero) return std::nullopt;
    if (negative) return value == 9223372036854775808ULL ? std::numeric_limits<long long>::min() : -static_cast<long long>(value);
    return static_cast<long long>(value);
}

std::optional<long long> to_int(std::string_view utf8, int base) { return to_int(decode(utf8), base); }

std::optional<double> to_float(std::u32string_view text) {
    std::u32string_view s = strip(text);
    bool negative = false;
    if (!s.empty() && (s.front() == U'+' || s.front() == U'-')) {
        negative = s.front() == U'-';
        s.remove_prefix(1);
    }
    std::string word;
    for (char32_t c : s) {
        if (c >= U'A' && c <= U'Z') c += 32;
        if (c > 0x7f) {
            int d = digit_value(c);
            if (d < 0) return std::nullopt;
            c = U'0' + static_cast<char32_t>(d);
        }
        word += static_cast<char>(c);
    }
    if (word == "inf" || word == "infinity") return negative ? -HUGE_VAL : HUGE_VAL;
    if (word == "nan") return std::nan("");
    /* digits [. digits] [e [sign] digits], '_' only between two digits. */
    std::string plain;
    std::size_t i = 0;
    auto digits = [&]() {
        std::size_t n = 0;
        while (i < word.size()) {
            if (word[i] >= '0' && word[i] <= '9') {
                plain += word[i++];
                ++n;
            } else if (word[i] == '_' && n && i + 1 < word.size() && word[i + 1] >= '0' && word[i + 1] <= '9') {
                ++i;
            } else {
                break;
            }
        }
        return n;
    };
    std::size_t whole = digits();
    std::size_t fraction = 0;
    long long first_digit_power = 0; /* where the first nonzero digit stands, for overflow */
    if (i < word.size() && word[i] == '.') {
        plain += word[i++];
        fraction = digits();
    }
    if (whole + fraction == 0) return std::nullopt;
    long long exponent = 0;
    if (i < word.size() && word[i] == 'e') {
        plain += word[i++];
        std::size_t sign_at = plain.size();
        if (i < word.size() && (word[i] == '+' || word[i] == '-')) plain += word[i++];
        if (digits() == 0) return std::nullopt;
        std::from_chars(plain.data() + sign_at + (plain[sign_at] == '+' ? 1 : 0), plain.data() + plain.size(), exponent);
        if (plain[sign_at] == '+') plain.erase(sign_at, 1);
    }
    if (i != word.size()) return std::nullopt;
    double value = 0;
    auto r = std::from_chars(plain.data(), plain.data() + plain.size(), value);
    if (r.ec == std::errc::result_out_of_range) {
        /* Python gives an infinity or zero. */
        std::size_t point = plain.find('.');
        std::size_t mantissa_end = plain.find('e');
        if (mantissa_end == std::string::npos) mantissa_end = plain.size();
        std::size_t int_digits = point == std::string::npos ? mantissa_end : point;
        first_digit_power = static_cast<long long>(int_digits);
        for (std::size_t k = 0; k < mantissa_end; ++k) {
            if (plain[k] == '.') continue;
            if (plain[k] != '0') break;
            --first_digit_power;
        }
        value = first_digit_power + exponent > 0 ? HUGE_VAL : 0.0;
    } else if (r.ec != std::errc() || r.ptr != plain.data() + plain.size()) {
        return std::nullopt;
    }
    return negative ? -value : value;
}

std::optional<double> to_float(std::string_view utf8) { return to_float(decode(utf8)); }

}  // namespace py
}  // namespace mmrl
