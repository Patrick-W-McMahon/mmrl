#ifndef MMRL_SHLEX_HPP
#define MMRL_SHLEX_HPP

#include <string>
#include <vector>

namespace mmrl {

/* Python's shlex.split. comments drops "#" to the end of a line, as
   configuration files do. Throws Error with Python's message
   ("No closing quotation", "No escaped character"). */
std::vector<std::string> shlex_split(const std::string &s, bool comments = false);
/* Python's shlex.quote. */
std::string shlex_quote(const std::string &s);

}  // namespace mmrl

#endif
