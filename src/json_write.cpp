/* Compact JSON writer for Value. */
#include "value.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace mmrl {
namespace {

void write_string(const std::string &s, std::string &out) {
    static const char hex[] = "0123456789abcdef";
    out += '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20 || c == 0x7f) {
                    out += "\\u00";
                    out += hex[c >> 4];
                    out += hex[c & 15];
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    out += '"';
}

/* Makes printf output locale-proof: some locales write ',' as the decimal point. */
void fix_decimal_point(char *buf) {
    for (char *p = buf; *p; ++p) {
        if (*p != '-' && *p != '+' && *p != 'e' && *p != 'E' && (*p < '0' || *p > '9')) *p = '.';
    }
}

/*
 * The shortest decimal form that reads back as the same double, written as
 * Python's repr writes floats: fixed notation from 1e-4 up to 1e16 (exclusive), else
 * exponent notation.
 */
void write_double(double d, std::string &out) {
    if (!std::isfinite(d)) {
        out += "null";
        return;
    }
    if (d == 0) {
        out += std::signbit(d) ? "-0.0" : "0.0";
        return;
    }
    char buf[48];
    for (int precision = 1; precision <= 17; ++precision) {
        std::snprintf(buf, sizeof buf, "%.*e", precision - 1, d);
        fix_decimal_point(buf);
        if (std::strtod(buf, nullptr) == d) break;
    }
    /* buf is "-d.ddde+XX": split it into sign, digits and exponent. */
    std::string text(buf);
    bool negative = text[0] == '-';
    if (negative) text.erase(0, 1);
    std::size_t e = text.find('e');
    int exponent = std::atoi(text.c_str() + e + 1);
    std::string digits;
    for (std::size_t i = 0; i < e; ++i) {
        if (text[i] != '.') digits += text[i];
    }
    while (digits.size() > 1 && digits.back() == '0') digits.pop_back();

    if (negative) out += '-';
    if (exponent >= -4 && exponent < 16) {
        if (exponent < 0) {
            out += "0.";
            out.append(static_cast<std::size_t>(-exponent - 1), '0');
            out += digits;
        } else if (static_cast<std::size_t>(exponent) + 1 >= digits.size()) {
            out += digits;
            out.append(static_cast<std::size_t>(exponent) + 1 - digits.size(), '0');
            out += ".0";
        } else {
            out += digits.substr(0, static_cast<std::size_t>(exponent) + 1);
            out += '.';
            out += digits.substr(static_cast<std::size_t>(exponent) + 1);
        }
    } else {
        out += digits.substr(0, 1);
        if (digits.size() > 1) {
            out += '.';
            out += digits.substr(1);
        }
        char exp_buf[16];
        std::snprintf(exp_buf, sizeof exp_buf, "e%c%02d", exponent < 0 ? '-' : '+', exponent < 0 ? -exponent : exponent);
        out += exp_buf;
    }
}

}  // namespace

std::string python_float(double d) {
    std::string out;
    if (std::isnan(d)) return "nan";
    if (std::isinf(d)) return d < 0 ? "-inf" : "inf";
    write_double(d, out);
    return out;
}

namespace {

void write_value(const Value &v, std::string &out) {
    switch (v.type()) {
        case Value::Type::Null: out += "null"; break;
        case Value::Type::Bool: out += v.as_bool() ? "true" : "false"; break;
        case Value::Type::Int: out += std::to_string(v.as_int()); break;
        case Value::Type::Double: write_double(v.as_double(), out); break;
        case Value::Type::String: write_string(v.as_string(), out); break;
        case Value::Type::Array: {
            out += '[';
            bool first = true;
            for (const Value &item : v.items()) {
                if (!first) out += ", ";
                first = false;
                write_value(item, out);
            }
            out += ']';
            break;
        }
        case Value::Type::Object: {
            out += '{';
            bool first = true;
            for (const auto &member : v.members()) {
                if (!first) out += ", ";
                first = false;
                write_string(member.first, out);
                out += ": ";
                write_value(member.second, out);
            }
            out += '}';
            break;
        }
    }
}

}  // namespace

void write_json(const Value &v, std::string &out) { write_value(v, out); }

}  // namespace mmrl
