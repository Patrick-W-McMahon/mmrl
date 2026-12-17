/* Smooth Streaming (PIFF) helpers: the header yt-dlp's IsmFD writes before the fragments. */
#ifndef MMRL_PIFF_HPP
#define MMRL_PIFF_HPP

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "manifest.hpp"

namespace mmrl {

/*
 * The ftyp and moov boxes for one track, as yt-dlp's write_piff_header builds
 * them. creation_time is Unix seconds, as yt-dlp writes it. Throws std::runtime_error for a stream yt-dlp can't write
 * (an unknown codec, a bad language code, values out of range).
 */
std::string piff_header(const IsmParams &params, std::uint32_t track_id, std::uint64_t creation_time);

/*
 * The track id in the first fragment's moof/traf/tfhd box, or nothing when the
 * fragment has no such box.
 */
std::optional<std::uint32_t> ism_track_id(std::string_view fragment);

}  // namespace mmrl

#endif
