/* Checks cli/style.cpp against values printed by yt-dlp's own
 * minicurses.format_text and Python's str.encode(encoding, "ignore"). */
#include "style.hpp"

#include <iostream>
#include <stdexcept>
#include <string>

using namespace mmrl::cli;

static int failures = 0;

static void check(const std::string &what, const std::string &got, const std::string &want) {
    if (got == want) return;
    ++failures;
    std::cerr << "FAIL " << what << "\n";
}

static std::string from_hex(const std::string &hex) {
    std::string out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2) out += static_cast<char>(std::stoi(hex.substr(i, 2), nullptr, 16));
    return out;
}

int main() {
    const std::string text = "a\x1b[0mb";
    check("red", format_text(text, "red"), "\x1b[0;31ma\x1b[0;31mb\x1b[0m");
    check("light blue", format_text(text, "light blue"), "\x1b[0;94ma\x1b[0;94mb\x1b[0m");
    check("bold white", format_text(text, "bold white"), "\x1b[1;37ma\x1b[1;37mb\x1b[0m");
    check("yellow on blue", format_text(text, "yellow on blue"),
          "\x1b[0;33m\x1b[44ma\x1b[0;33m\x1b[44mb\x1b[0m");
    check("light black", format_text(text, "light black"), "\x1b[0;90ma\x1b[0;90mb\x1b[0m");
    bool threw = false;
    try {
        format_text(text, "invert green");
    } catch (const std::invalid_argument &) {
        threw = true;
    }
    if (!threw) {
        ++failures;
        std::cerr << "FAIL invert green should be refused\n";
    }

    const std::string s = "caf\xc3\xa9 \xe2\x80\x94 \xe2\x80\x9cx\xe2\x80\x9d \xe2\x82\xac \xe2\x89\x88 \xc3\xb1";
    check("cp1252", encode_text(s, *output_encoding("cp1252")), from_hex("636166e920972093789420802020f1"));
    check("latin-1", encode_text(s, *output_encoding("latin-1")), from_hex("636166e9202078202020f1"));
    check("ascii", encode_text(s, *output_encoding("ascii")), from_hex("636166202078202020"));
    check("utf-8", encode_text(s, *output_encoding("utf-8")), s);
    check("strip", remove_terminal_sequences(format_text("abc", "green")), "abc");

    std::cout << (failures == 0 ? "style checks passed\n" : "style checks failed\n");
    return failures == 0 ? 0 : 1;
}
