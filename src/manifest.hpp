#ifndef MMRL_MANIFEST_HPP
#define MMRL_MANIFEST_HPP

#include "value.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mmrl {

/* One piece of a fragmented stream: an absolute URL, or a path under the format's fragment_base_url. */
struct Fragment {
    std::string location;
    bool is_path = false;
    std::optional<double> duration; /* Seconds. */
};
using FragmentList = std::vector<Fragment>;

constexpr std::size_t kMaxFragments = 500000;

/* What the Smooth Streaming downloader needs to write the stream's header (yt-dlp's _download_params). */
struct IsmParams {
    std::string stream_type; /* "video", "audio" or "text". */
    long long duration = 0;
    long long timescale = 10000000;
    long long width = 0;
    long long height = 0;
    std::string fourcc;
    std::string language = "und";
    std::string codec_private_data; /* Hex. */
    long long sampling_rate = 0;
    long long channels = 2;
    long long bits_per_sample = 16;
    long long nal_unit_length_field = 4;
};

/*
 * A format found in a manifest, as yt-dlp's parser builds it: fields holds
 * yt-dlp's keys in its order, nulls included, except "fragments" and
 * "_download_params", which are kept natively.
 */
struct ManifestFormat {
    Value fields = Value::object();
    std::shared_ptr<const FragmentList> fragments;
    std::shared_ptr<const IsmParams> ism;
};

struct ManifestResult {
    std::vector<ManifestFormat> formats;
    /* Subtitle tracks in the order found, each with its language key. */
    std::vector<std::pair<std::string, ManifestFormat>> subtitles;
};

struct ManifestOptions {
    std::optional<std::string> id;  /* m3u8_id, mpd_id or ism_id. */
    std::optional<std::string> ext; /* HLS only. */
    std::optional<double> preference;
    std::optional<double> quality;
    bool live = false; /* HLS only: keep format ids that do not depend on bandwidth. */
};

/*
 * Ports of yt-dlp's InfoExtractor._parse_m3u8_formats_and_subtitles,
 * _parse_mpd_formats_and_subtitles and _parse_ism_formats_and_subtitles.
 * url is where the manifest was fetched from, after redirects. Throw
 * std::runtime_error when yt-dlp would fail on the document.
 */
ManifestResult parse_m3u8(std::string_view doc, const std::string &url, const ManifestOptions &options);
ManifestResult parse_mpd(std::string_view doc, const std::string &url, const ManifestOptions &options);
ManifestResult parse_ism(std::string_view doc, const std::string &url, const ManifestOptions &options);

/* yt-dlp's HlsFD._has_drm: FairPlay, PlayReady or Flash Access keys. */
bool hls_has_drm(std::string_view doc);

/* yt-dlp's parse_m3u8_attributes, for one tag line. */
std::vector<std::pair<std::string, std::string>> parse_m3u8_attributes(std::string_view line);

/* yt-dlp's parse_codecs: vcodec, acodec, dynamic_range and scodec, or an empty object. */
Value parse_codecs(std::string_view codecs);

/* yt-dlp's parse_duration, for the ISO 8601 and clock forms manifests use. */
std::optional<double> parse_duration(std::string_view s);

/* Python's str.splitlines. */
std::vector<std::string_view> split_lines(std::string_view s);

}  // namespace mmrl

#endif
