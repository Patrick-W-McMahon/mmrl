/* Checks the --match-filters language against yt-dlp's own match_str
   (vectors from tests/tools/gen_match_filter_vectors.py). */
#include "match_filter.hpp"
#include "value.hpp"

#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

using mmrl::Value;

int main() {
    std::ifstream in(MMRL_TEST_FIXTURES "/match_filter_vectors.json", std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    Value doc;
    if (!mmrl::read_json(ss.str(), doc)) {
        std::cerr << "cannot read match_filter_vectors.json\n";
        return 1;
    }
    const auto &infos = doc.find("infos")->items();
    int failures = 0, count = 0;
    for (const Value &c : doc.find("cases")->items()) {
        ++count;
        const std::string filter = c.find("filter")->as_string();
        const Value &info = infos.at(static_cast<std::size_t>(c.find("info")->as_int()));
        mmrl::MatchIncomplete inc;
        const Value &iv = *c.find("incomplete");
        if (iv.is_bool()) inc.all = iv.as_bool();
        else
            for (const Value &k : iv.items()) inc.keys.insert(k.as_string());
        std::string want, got;
        if (const Value *r = c.find("result")) want = r->as_bool() ? "true" : "false";
        else if (const Value *e = c.find("error")) want = "error: " + e->as_string();
        else want = "type error";
        try {
            got = mmrl::match_str(filter, info, inc) ? "true" : "false";
        } catch (const mmrl::MatchTypeError &) {
            got = "type error";
        } catch (const mmrl::Error &e) {
            got = std::string("error: ") + e.what();
        }
        if (want != got) {
            ++failures;
            std::cerr << "FAIL filter [" << filter << "] info " << c.find("info")->as_int() << " incomplete "
                      << (iv.is_bool() ? (iv.as_bool() ? "all" : "none") : "some") << ": want " << want << ", got "
                      << got << "\n";
        }
    }
    std::cout << count << " match filter cases, " << failures << " differences\n";
    return failures ? 1 : 0;
}
