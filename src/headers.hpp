/*
 * Request headers as yt-dlp keeps them: HTTPHeaderDict, which looks names up
 * without regard to case and stores them in str.title() form, and the
 * per-format headers that YoutubeDL._calc_headers works out.
 */
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mmrl {

using HeaderList = std::vector<std::pair<std::string, std::string>>;

/* Python's str.title() on an ASCII header name: a letter after a letter is lower case, any other is upper case. */
std::string title_case(std::string_view name);

/* True if a and b name the same header. */
bool same_header(std::string_view a, std::string_view b);

/* HTTPHeaderDict.__setitem__: the name title-cased, the value without spaces around it.
   A header already there keeps its place and takes the new value. */
void header_set(HeaderList &headers, std::string_view name, std::string_view value);
/* HTTPHeaderDict(headers, more): more's values win. */
void header_update(HeaderList &headers, const HeaderList &more);
const std::string *header_get(const HeaderList &headers, std::string_view name);
void header_remove(HeaderList &headers, std::string_view name);

/* clean_headers, then the Cookie pop of _calc_headers. */
void clean_headers(HeaderList &headers);

/* Why name: value cannot be a request header, or nothing if it can.
   cookie_ok: a Cookie header is allowed (the instance's headers); adapters cannot set one. */
std::optional<std::string> header_problem(std::string_view name, std::string_view value, bool cookie_ok);

constexpr std::size_t kMaxRequestHeaders = 64;

}  // namespace mmrl
