#ifndef MMRL_XML_HPP
#define MMRL_XML_HPP

#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mmrl::xml {

/*
 * A small XML reader for manifests (DASH MPD and Smooth Streaming).
 * Names are resolved the way Python's ElementTree does it: an element has a
 * namespace URI and a local name, and an attribute with a prefix is keyed
 * "{uri}local". No DTDs, no entity declarations, no external anything.
 */
struct Element {
    std::string ns;   /* Namespace URI, empty for none. */
    std::string name; /* Local name. */
    std::vector<std::pair<std::string, std::string>> attributes;
    std::string text; /* Character data before the first child, as ElementTree's .text. */
    bool has_text = false;
    std::string tail; /* Character data after this element's end tag, as ElementTree's .tail. */
    std::vector<std::unique_ptr<Element>> children;

    const std::string *attribute(std::string_view key) const;
    /* The first child, or all children, with this namespace and local name. */
    const Element *find(std::string_view ns, std::string_view name) const;
    std::vector<const Element *> find_all(std::string_view ns, std::string_view name) const;
};

/* Parses a whole document. Throws std::runtime_error with a message on malformed input
   or when it nests deeper than 256 or has more than 4 million elements. */
std::unique_ptr<Element> parse(std::string_view document);

}  // namespace mmrl::xml

#endif
