/*
 * The options of `mmrl`. The names, destinations and defaults are the ones
 * yt-dlp uses, so its command lines and configuration files work unchanged;
 * the help text is MMRL's own.
 *
 * Generated once from yt-dlp's option list, then edited by hand.
 */
#include "cli.hpp"

namespace mmrl::cli {

namespace {

Value V(const char *json) {
    Value v;
    read_json(json, v);
    return v;
}

}  // namespace

void add_options(Parser &p) {
    p.group("General Options");
    {
        Option &o = p.add({"-h", "--help"}, Act::StoreTrue, "print_help");
        o.describe("Show this help and exit");
    }
    {
        Option &o = p.add({"--version"}, Act::Version, "");
        o.describe("Show the MMRL version and exit");
    }
    {
        Option &o = p.add({"-U", "--update"}, Act::StoreConst, "update_self");
        o.constant(V("\"stable\""));
        o.describe("Accepted so yt-dlp command lines work; MMRL does not update itself, so update it the way you installed it");
    }
    {
        Option &o = p.add({"--no-update"}, Act::StoreFalse, "update_self");
        o.describe("Do not look for updates (default)");
    }
    {
        Option &o = p.add({"--update-to"}, Act::Store, "update_self");
        o.meta("[CHANNEL]@[TAG]");
        o.describe("Accepted so yt-dlp command lines work; MMRL does not update itself");
    }
    {
        Option &o = p.add({"-i", "--ignore-errors"}, Act::StoreTrue, "ignoreerrors");
        o.describe("Keep going after download and post-processing errors; a failed post-processing step still counts as a finished download");
    }
    {
        Option &o = p.add({"--no-abort-on-error"}, Act::StoreConst, "ignoreerrors");
        o.constant(V("\"only_download\""));
        o.describe("After a failed download, go on with the next video, as for missing videos in a playlist (default)");
    }
    {
        Option &o = p.add({"--abort-on-error", "--no-ignore-errors"}, Act::StoreFalse, "ignoreerrors");
        o.describe("Stop at the first error (also --no-ignore-errors)");
    }
    {
        Option &o = p.add({"--list-extractors"}, Act::StoreTrue, "list_extractors");
        o.describe("List the adapters MMRL has and exit");
    }
    {
        Option &o = p.add({"--extractor-descriptions"}, Act::StoreTrue, "list_extractor_descriptions");
        o.describe("Describe each adapter and exit");
    }
    {
        Option &o = p.add({"--use-extractors", "--ies"}, Act::List, "allowed_extractors");
        o.meta("NAMES");
        o.describe("Adapters to use, by name or regex, separated by commas; \"all\", \"default\" and \"end\" work, and \"-name\" leaves one out (also --ies)");
    }
    {
        Option &o = p.add({"--force-generic-extractor"}, Act::StoreTrue, "force_generic_extractor");
        o.hide();
    }
    {
        Option &o = p.add({"--default-search"}, Act::Store, "default_search");
        o.meta("PREFIX");
        o.describe("Search prefix for a target that is not a URL, e.g. \"ytsearch\"; \"auto\" guesses, \"auto_warning\" guesses and warns, \"error\" refuses, and \"fixup_error\" (default) repairs broken URLs or refuses");
    }
    {
        Option &o = p.add({"--ignore-config", "--no-config"}, Act::StoreTrue, "ignoreconfig");
        o.describe("Read no more configuration files, apart from those named by --config-locations (also --no-config)");
    }
    {
        Option &o = p.add({"--no-config-locations"}, Act::StoreConst, "config_locations");
        o.constant(V("null"));
        o.describe("Read no extra configuration files (default); inside a configuration file, forget the --config-locations given before it");
    }
    {
        Option &o = p.add({"--config-locations"}, Act::Append, "config_locations");
        o.meta("PATH");
        o.describe("An extra configuration file, or a directory holding mmrl.conf (\"-\" reads standard input); can be given more than once");
    }
    {
        Option &o = p.add({"--plugin-dirs"}, Act::List, "plugin_dirs");
        o.meta("DIR");
        o.list_split = false;
        o.describe("Another directory to look for plugins in; \"default\" means the usual places (default)");
    }
    {
        Option &o = p.add({"--no-plugin-dirs"}, Act::StoreConst, "plugin_dirs");
        o.constant(V("[]"));
        o.describe("Forget every plugin directory, including the default ones");
    }
    {
        Option &o = p.add({"--js-runtimes"}, Act::List, "js_runtimes");
        o.meta("RUNTIME[:PATH]");
        o.list_split = false;
        o.describe("A JavaScript runtime that adapters may use, with an optional path: deno, node, quickjs or bun");
    }
    {
        Option &o = p.add({"--no-js-runtimes"}, Act::StoreConst, "js_runtimes");
        o.constant(V("[]"));
        o.describe("Forget every JavaScript runtime given so far, including deno");
    }
    {
        Option &o = p.add({"--remote-components"}, Act::List, "remote_components");
        o.meta("COMPONENT");
        o.list_split = false;
        o.describe("A component MMRL may fetch when it needs one, e.g. ejs:github");
    }
    {
        Option &o = p.add({"--no-remote-components"}, Act::StoreConst, "remote_components");
        o.constant(V("[]"));
        o.describe("Fetch no components");
    }
    {
        Option &o = p.add({"--flat-playlist"}, Act::StoreConst, "extract_flat");
        o.constant(V("\"in_playlist\""));
        o.describe("List the entries of a playlist without extracting each one");
    }
    {
        Option &o = p.add({"--no-flat-playlist"}, Act::StoreFalse, "extract_flat");
        o.describe("Extract every entry of a playlist (default)");
    }
    {
        Option &o = p.add({"--live-from-start"}, Act::StoreTrue, "live_from_start");
        o.describe("Download live streams from their start where the site allows it");
    }
    {
        Option &o = p.add({"--no-live-from-start"}, Act::StoreFalse, "live_from_start");
        o.describe("Download live streams from now (default)");
    }
    {
        Option &o = p.add({"--wait-for-video"}, Act::Store, "wait_for_video");
        o.meta("MIN[-MAX]");
        o.describe("Wait for a scheduled stream to start, retrying every MIN seconds, or a random time between MIN and MAX");
    }
    {
        Option &o = p.add({"--no-wait-for-video"}, Act::StoreConst, "wait_for_video");
        o.constant(V("null"));
        o.describe("Do not wait for scheduled streams (default)");
    }
    {
        Option &o = p.add({"--mark-watched"}, Act::StoreTrue, "mark_watched");
        o.describe("Mark videos as watched, even with --simulate");
    }
    {
        Option &o = p.add({"--no-mark-watched"}, Act::StoreFalse, "mark_watched");
        o.describe("Do not mark videos as watched (default)");
    }
    {
        Option &o = p.add({"--no-colors", "--no-colours"}, Act::StoreConst, "color");
        o.constant(V("{\"stdout\": \"no_color\", \"stderr\": \"no_color\"}"));
        o.hide();
    }
    {
        Option &o = p.add({"--color"}, Act::Dict, "color");
        o.meta("[STREAM:]POLICY");
        o.dict_keys = "stdout|stderr";
        o.dict_default = {"stdout", "stderr"};
        o.dict_process = Option::DictProcess::Strip;
        o.describe("When to color output: always, auto, auto-tty, never, no_color or no_color-tty, optionally for one STREAM (stdout or stderr)");
    }
    {
        Option &o = p.add({"--compat-options"}, Act::Set, "compat_opts");
        o.meta("OPTS");
        o.set_allowed = {"abort-on-error", "allow-unsafe-exec-expansion", "allow-unsafe-ext", "embed-metadata", "embed-thumbnail-atomicparsley", "filename", "filename-sanitization", "format-sort", "format-spec", "list-formats", "manifest-filesize-approx", "mtime-by-default", "multistreams", "no-attach-info-json", "no-certifi", "no-clean-infojson", "no-direct-merge", "no-external-downloader-progress", "no-keep-subs", "no-live-chat", "no-playlist-metafiles", "no-youtube-channel-redirect", "no-youtube-prefer-utc-upload-date", "no-youtube-unavailable-videos", "playlist-index", "playlist-match-filter", "prefer-legacy-http-handler", "prefer-vp9-sort", "seperate-video-versions"};
        o.set_aliases.push_back({"youtube-dl", {"all", "-multistreams", "-playlist-match-filter", "-manifest-filesize-approx", "-allow-unsafe-ext", "-prefer-vp9-sort", "-allow-unsafe-exec-expansion"}});
        o.set_aliases.push_back({"youtube-dlc", {"all", "-no-youtube-channel-redirect", "-no-live-chat", "-playlist-match-filter", "-manifest-filesize-approx", "-allow-unsafe-ext", "-prefer-vp9-sort", "-allow-unsafe-exec-expansion"}});
        o.set_aliases.push_back({"2021", {"2022", "no-certifi", "filename-sanitization"}});
        o.set_aliases.push_back({"2022", {"2023", "no-external-downloader-progress", "playlist-match-filter", "prefer-legacy-http-handler", "manifest-filesize-approx"}});
        o.set_aliases.push_back({"2023", {"2024", "prefer-vp9-sort"}});
        o.set_aliases.push_back({"2024", {"2025", "mtime-by-default"}});
        o.set_aliases.push_back({"2025", {}});
        o.describe("Turn back some changes from youtube-dl or older yt-dlp behaviour, separated by commas");
    }
    {
        Option &o = p.add({"--alias"}, Act::Alias, "_");
        o.args(2);
        o.meta("ALIASES OPTIONS");
        o.describe("Make ALIASES (separated by commas, \"--\" added unless they start with \"-\") stand for OPTIONS; {0}, {1}, ... take the alias's arguments");
    }
    {
        Option &o = p.add({"-t", "--preset-alias"}, Act::Preset, "_");
        o.meta("PRESET");
        o.describe("Use a predefined set of options: mp3, aac, mp4, mkv or sleep");
    }
    p.group("Network Options");
    {
        Option &o = p.add({"--proxy"}, Act::Store, "proxy");
        o.meta("URL");
        o.describe("An HTTP, HTTPS or SOCKS proxy, e.g. socks5://user:pass@127.0.0.1:1080; \"\" connects directly");
    }
    {
        Option &o = p.add({"--socket-timeout"}, Act::Store, "socket_timeout");
        o.floating();
        o.meta("SECONDS");
        o.describe("Seconds to wait before a connection is given up");
    }
    {
        Option &o = p.add({"--source-address"}, Act::Store, "source_address");
        o.meta("IP");
        o.describe("Local IP address to connect from");
    }
    {
        Option &o = p.add({"--impersonate"}, Act::Store, "impersonate");
        o.meta("CLIENT[:OS]");
        o.describe("A browser to look like on requests, e.g. chrome-110:windows-10; MMRL reads the value but does not impersonate browsers");
    }
    {
        Option &o = p.add({"--list-impersonate-targets"}, Act::StoreTrue, "list_impersonate_targets");
        o.describe("List the browsers that can be impersonated (none in MMRL)");
    }
    {
        Option &o = p.add({"-4", "--force-ipv4"}, Act::StoreConst, "source_address");
        o.constant(V("\"0.0.0.0\""));
        o.describe("Connect over IPv4 only");
    }
    {
        Option &o = p.add({"-6", "--force-ipv6"}, Act::StoreConst, "source_address");
        o.constant(V("\"::\""));
        o.describe("Connect over IPv6 only");
    }
    {
        Option &o = p.add({"--enable-file-urls"}, Act::StoreTrue, "enable_file_urls");
        o.describe("Allow file:// URLs; off by default for safety");
    }
    p.group("Geo-restriction");
    {
        Option &o = p.add({"--geo-verification-proxy"}, Act::Store, "geo_verification_proxy");
        o.meta("URL");
        o.describe("A proxy used only to check the IP address on sites that restrict by country");
    }
    {
        Option &o = p.add({"--xff"}, Act::Store, "geo_bypass");
        o.meta("VALUE");
        o.describe("How to handle X-Forwarded-For for sites that restrict by country: \"default\" or \"never\". MMRL does not fake a location, so country codes and IP blocks are refused");
    }
    {
        Option &o = p.add({"--geo-bypass"}, Act::StoreConst, "geo_bypass");
        o.constant(V("\"default\""));
        o.hide();
    }
    {
        Option &o = p.add({"--no-geo-bypass"}, Act::StoreConst, "geo_bypass");
        o.constant(V("\"never\""));
        o.hide();
    }
    {
        Option &o = p.add({"--geo-bypass-country"}, Act::Store, "geo_bypass");
        o.meta("CODE");
        o.hide();
    }
    {
        Option &o = p.add({"--geo-bypass-ip-block"}, Act::Store, "geo_bypass");
        o.meta("IP_BLOCK");
        o.hide();
    }
    p.group("Video Selection");
    {
        Option &o = p.add({"--playlist-start"}, Act::Store, "playliststart");
        o.integer();
        o.meta("NUMBER");
        o.hide();
    }
    {
        Option &o = p.add({"--playlist-end"}, Act::Store, "playlistend");
        o.integer();
        o.meta("NUMBER");
        o.hide();
    }
    {
        Option &o = p.add({"-I", "--playlist-items"}, Act::Store, "playlist_items");
        o.meta("ITEM_SPEC");
        o.describe("Which playlist entries to process, by index: e.g. \"1:3,7,-5::2\"");
    }
    {
        Option &o = p.add({"--match-title"}, Act::Store, "matchtitle");
        o.meta("REGEX");
        o.hide();
    }
    {
        Option &o = p.add({"--reject-title"}, Act::Store, "rejecttitle");
        o.meta("REGEX");
        o.hide();
    }
    {
        Option &o = p.add({"--min-filesize"}, Act::Store, "min_filesize");
        o.meta("SIZE");
        o.describe("Skip a file smaller than SIZE, e.g. 50k or 44.6M");
    }
    {
        Option &o = p.add({"--max-filesize"}, Act::Store, "max_filesize");
        o.meta("SIZE");
        o.describe("Skip a file larger than SIZE, e.g. 50k or 44.6M");
    }
    {
        Option &o = p.add({"--date"}, Act::Store, "date");
        o.meta("DATE");
        o.describe("Only videos uploaded on this date: YYYYMMDD, or now, today or yesterday, optionally minus N days, weeks, months or years");
    }
    {
        Option &o = p.add({"--datebefore"}, Act::Store, "datebefore");
        o.meta("DATE");
        o.describe("Only videos uploaded on or before this date (same forms as --date)");
    }
    {
        Option &o = p.add({"--dateafter"}, Act::Store, "dateafter");
        o.meta("DATE");
        o.describe("Only videos uploaded on or after this date (same forms as --date)");
    }
    {
        Option &o = p.add({"--min-views"}, Act::Store, "min_views");
        o.integer();
        o.meta("COUNT");
        o.hide();
    }
    {
        Option &o = p.add({"--max-views"}, Act::Store, "max_views");
        o.integer();
        o.meta("COUNT");
        o.hide();
    }
    {
        Option &o = p.add({"--match-filters"}, Act::Append, "match_filter");
        o.meta("FILTER");
        o.describe("Only videos that pass this filter, e.g. \"like_count>?100 & description~='(?i)cats'\"; given twice, a video passing either is kept, and \"-\" asks for each video");
    }
    {
        Option &o = p.add({"--no-match-filters"}, Act::StoreConst, "match_filter");
        o.constant(V("null"));
        o.describe("Use no --match-filters (default)");
    }
    {
        Option &o = p.add({"--break-match-filters"}, Act::Append, "breaking_match_filter");
        o.meta("FILTER");
        o.describe("Like --match-filters, but stop everything at the first video that fails");
    }
    {
        Option &o = p.add({"--no-break-match-filters"}, Act::StoreConst, "breaking_match_filter");
        o.constant(V("null"));
        o.describe("Use no --break-match-filters (default)");
    }
    {
        Option &o = p.add({"--no-playlist"}, Act::StoreTrue, "noplaylist");
        o.describe("For a URL that is both a video and a playlist, take only the video");
    }
    {
        Option &o = p.add({"--yes-playlist"}, Act::StoreFalse, "noplaylist");
        o.describe("For a URL that is both a video and a playlist, take the playlist");
    }
    {
        Option &o = p.add({"--age-limit"}, Act::Store, "age_limit");
        o.integer();
        o.meta("YEARS");
        o.describe("Only videos suitable for this age");
    }
    {
        Option &o = p.add({"--download-archive"}, Act::Store, "download_archive");
        o.meta("FILE");
        o.describe("Skip videos listed in FILE, and add every downloaded video to it");
    }
    {
        Option &o = p.add({"--no-download-archive"}, Act::StoreConst, "download_archive");
        o.constant(V("null"));
        o.describe("Use no archive file (default)");
    }
    {
        Option &o = p.add({"--max-downloads"}, Act::Store, "max_downloads");
        o.integer();
        o.meta("NUMBER");
        o.describe("Stop after NUMBER downloads");
    }
    {
        Option &o = p.add({"--break-on-existing"}, Act::StoreTrue, "break_on_existing");
        o.describe("Stop at the first video that is already in the archive");
    }
    {
        Option &o = p.add({"--no-break-on-existing"}, Act::StoreFalse, "break_on_existing");
        o.describe("Go on past videos already in the archive (default)");
    }
    {
        Option &o = p.add({"--break-on-reject"}, Act::StoreTrue, "break_on_reject");
        o.hide();
    }
    {
        Option &o = p.add({"--break-per-input"}, Act::StoreTrue, "break_per_url");
        o.describe("Make --max-downloads, --break-on-existing, --break-match-filters and autonumber start again for each input URL");
    }
    {
        Option &o = p.add({"--no-break-per-input"}, Act::StoreFalse, "break_per_url");
        o.describe("Let --break-on-existing and the like stop the whole run (default)");
    }
    {
        Option &o = p.add({"--skip-playlist-after-errors"}, Act::Store, "skip_playlist_after_errors");
        o.integer();
        o.meta("N");
        o.describe("Skip the rest of a playlist after this many failed entries");
    }
    p.group("Download Options");
    {
        Option &o = p.add({"-N", "--concurrent-fragments"}, Act::Store, "concurrent_fragment_downloads");
        o.integer();
        o.meta("N");
        o.describe("How many fragments of an HLS or DASH video to download at once (default is 1)");
    }
    {
        Option &o = p.add({"-r", "--limit-rate", "--rate-limit"}, Act::Store, "ratelimit");
        o.meta("RATE");
        o.describe("Highest download rate in bytes per second, e.g. 50K or 4.2M");
    }
    {
        Option &o = p.add({"--throttled-rate"}, Act::Store, "throttledratelimit");
        o.meta("RATE");
        o.describe("Lowest download rate in bytes per second; slower means the site is throttling, and the video is extracted again");
    }
    {
        Option &o = p.add({"-R", "--retries"}, Act::Store, "retries");
        o.meta("RETRIES");
        o.describe("How many times to retry (default is 10), or \"infinite\"");
    }
    {
        Option &o = p.add({"--file-access-retries"}, Act::Store, "file_access_retries");
        o.meta("RETRIES");
        o.describe("How many times to retry when a file can't be opened (default is 3), or \"infinite\"");
    }
    {
        Option &o = p.add({"--fragment-retries"}, Act::Store, "fragment_retries");
        o.meta("RETRIES");
        o.describe("How many times to retry a fragment (default is 10), or \"infinite\"");
    }
    {
        Option &o = p.add({"--retry-sleep"}, Act::Dict, "retry_sleep");
        o.meta("[TYPE:]EXPR");
        o.dict_keys = "http|fragment|file_access|extractor";
        o.dict_default = {"http"};
        o.describe("Seconds to wait between retries, optionally for one TYPE (http, fragment, file_access or extractor); \"linear=START[:END[:STEP]]\" and \"exp=START[:END[:BASE]]\" grow the wait");
    }
    {
        Option &o = p.add({"--skip-unavailable-fragments", "--no-abort-on-unavailable-fragments"}, Act::StoreTrue, "skip_unavailable_fragments");
        o.describe("Leave out fragments that can't be downloaded (default) (also --no-abort-on-unavailable-fragments)");
    }
    {
        Option &o = p.add({"--abort-on-unavailable-fragments", "--no-skip-unavailable-fragments"}, Act::StoreFalse, "skip_unavailable_fragments");
        o.describe("Stop when a fragment can't be downloaded (also --no-skip-unavailable-fragments)");
    }
    {
        Option &o = p.add({"--keep-fragments"}, Act::StoreTrue, "keep_fragments");
        o.describe("Keep the downloaded fragments after the download is finished");
    }
    {
        Option &o = p.add({"--no-keep-fragments"}, Act::StoreFalse, "keep_fragments");
        o.describe("Delete the fragments once the download is finished (default)");
    }
    {
        Option &o = p.add({"--buffer-size"}, Act::Store, "buffersize");
        o.meta("SIZE");
        o.describe("Size of the download buffer, e.g. 1024 or 16K (default is 1024)");
    }
    {
        Option &o = p.add({"--resize-buffer"}, Act::StoreFalse, "noresizebuffer");
        o.describe("Grow and shrink the buffer from --buffer-size as needed (default)");
    }
    {
        Option &o = p.add({"--no-resize-buffer"}, Act::StoreTrue, "noresizebuffer");
        o.describe("Keep the buffer at --buffer-size");
    }
    {
        Option &o = p.add({"--http-chunk-size"}, Act::Store, "http_chunk_size");
        o.meta("SIZE");
        o.describe("Download over HTTP in chunks of this size, e.g. 10485760 or 10M; some sites throttle less that way");
    }
    {
        Option &o = p.add({"--test"}, Act::StoreTrue, "test");
        o.hide();
    }
    {
        Option &o = p.add({"--playlist-reverse"}, Act::StoreTrue, "playlist_reverse");
        o.hide();
    }
    {
        Option &o = p.add({"--no-playlist-reverse"}, Act::StoreFalse, "playlist_reverse");
        o.hide();
    }
    {
        Option &o = p.add({"--playlist-random"}, Act::StoreTrue, "playlist_random");
        o.describe("Process playlist entries in random order");
    }
    {
        Option &o = p.add({"--lazy-playlist"}, Act::StoreTrue, "lazy_playlist");
        o.describe("Process playlist entries as they arrive; n_entries, --playlist-random and --playlist-reverse are then not available");
    }
    {
        Option &o = p.add({"--no-lazy-playlist"}, Act::StoreFalse, "lazy_playlist");
        o.describe("Read the whole playlist before processing entries (default)");
    }
    {
        Option &o = p.add({"--hls-prefer-native"}, Act::StoreTrue, "hls_prefer_native");
        o.hide();
    }
    {
        Option &o = p.add({"--hls-prefer-ffmpeg"}, Act::StoreFalse, "hls_prefer_native");
        o.hide();
    }
    {
        Option &o = p.add({"--hls-use-mpegts"}, Act::StoreTrue, "hls_use_mpegts");
        o.describe("Keep HLS videos in an MPEG-TS container, which some players can play while it downloads");
    }
    {
        Option &o = p.add({"--no-hls-use-mpegts"}, Act::StoreFalse, "hls_use_mpegts");
        o.describe("Do not keep HLS videos in MPEG-TS (default unless the video is live)");
    }
    {
        Option &o = p.add({"--download-sections"}, Act::Append, "download_ranges");
        o.meta("REGEX");
        o.describe("Download only chapters matching this regex, or with a leading \"*\", time ranges such as \"*10:15-inf\"; can be given more than once");
    }
    {
        Option &o = p.add({"--downloader", "--external-downloader"}, Act::Dict, "external_downloader");
        o.meta("[PROTO:]NAME");
        o.dict_keys = "http|ftp|m3u8|dash|rtmp";
        o.dict_default = {"default"};
        o.dict_process = Option::DictProcess::Strip;
        o.describe("External downloader to use, optionally for one protocol (http, ftp, m3u8, dash or rtmp); \"native\" is MMRL's own");
    }
    {
        Option &o = p.add({"--downloader-args", "--external-downloader-args"}, Act::Dict, "external_downloader_args");
        o.meta("NAME:ARGS");
        o.dict_keys = "ffmpeg_[io]\\d*|aria2c|axel|curl|ffmpeg|httpie|wget";
        o.dict_default = {"default"};
        o.dict_process = Option::DictProcess::Split;
        o.describe("Arguments for the external downloader, optionally prefixed with its name and a colon");
    }
    p.group("Filesystem Options");
    {
        Option &o = p.add({"-a", "--batch-file"}, Act::Store, "batchfile");
        o.meta("FILE");
        o.describe("Read URLs from FILE, one per line (\"-\" for standard input); lines starting with \"#\", \";\" or \"]\" are skipped");
    }
    {
        Option &o = p.add({"--no-batch-file"}, Act::StoreConst, "batchfile");
        o.constant(V("null"));
        o.describe("Read no batch file (default)");
    }
    {
        Option &o = p.add({"--id"}, Act::StoreTrue, "useid");
        o.hide();
    }
    {
        Option &o = p.add({"-P", "--paths"}, Act::Dict, "paths");
        o.meta("[TYPES:]PATH");
        o.dict_keys = "home|temp|chapter|subtitle|thumbnail|description|annotation|infojson|link|pl_video|pl_thumbnail|pl_description|pl_infojson";
        o.dict_default = {"home"};
        o.describe("Where files go: a home path, optionally a temp path, or TYPES:PATH for one kind of file");
    }
    {
        Option &o = p.add({"-o", "--output"}, Act::Dict, "outtmpl");
        o.meta("[TYPES:]TEMPLATE");
        o.dict_keys = "chapter|subtitle|thumbnail|description|annotation|infojson|link|pl_video|pl_thumbnail|pl_description|pl_infojson";
        o.dict_default = {"default"};
        o.describe("File name template, optionally for one TYPE of file; see the output template documentation");
    }
    {
        Option &o = p.add({"--output-na-placeholder"}, Act::Store, "outtmpl_na_placeholder");
        o.meta("TEXT");
        o.describe("Text for missing fields in --output (default: \"NA\")");
    }
    {
        Option &o = p.add({"--autonumber-size"}, Act::Store, "autonumber_size");
        o.integer();
        o.meta("NUMBER");
        o.hide();
    }
    {
        Option &o = p.add({"--autonumber-start"}, Act::Store, "autonumber_start");
        o.integer();
        o.meta("NUMBER");
        o.hide();
    }
    {
        Option &o = p.add({"--restrict-filenames"}, Act::StoreTrue, "restrictfilenames");
        o.describe("Use only ASCII in file names, with no \"&\" or spaces");
    }
    {
        Option &o = p.add({"--no-restrict-filenames"}, Act::StoreFalse, "restrictfilenames");
        o.describe("Allow any characters in file names (default)");
    }
    {
        Option &o = p.add({"--windows-filenames"}, Act::StoreTrue, "windowsfilenames");
        o.describe("Make file names safe for Windows");
    }
    {
        Option &o = p.add({"--no-windows-filenames"}, Act::StoreFalse, "windowsfilenames");
        o.describe("Change file names as little as possible");
    }
    {
        Option &o = p.add({"--trim-filenames", "--trim-file-names"}, Act::Store, "trim_file_name");
        o.integer();
        o.meta("LENGTH");
        o.describe("Shorten file names, without the extension, to this many characters");
    }
    {
        Option &o = p.add({"-w", "--no-overwrites"}, Act::StoreFalse, "overwrites");
        o.describe("Overwrite no files");
    }
    {
        Option &o = p.add({"--force-overwrites", "--yes-overwrites"}, Act::StoreTrue, "overwrites");
        o.describe("Overwrite the video and the files beside it; implies --no-continue");
    }
    {
        Option &o = p.add({"--no-force-overwrites"}, Act::StoreConst, "overwrites");
        o.constant(V("null"));
        o.describe("Keep the video, but overwrite the files beside it (default)");
    }
    {
        Option &o = p.add({"-c", "--continue"}, Act::StoreTrue, "continue_dl");
        o.describe("Resume partly downloaded files and fragments (default)");
    }
    {
        Option &o = p.add({"--no-continue"}, Act::StoreFalse, "continue_dl");
        o.describe("Start downloads again from the beginning");
    }
    {
        Option &o = p.add({"--part"}, Act::StoreFalse, "nopart");
        o.describe("Download into .part files first (default)");
    }
    {
        Option &o = p.add({"--no-part"}, Act::StoreTrue, "nopart");
        o.describe("Write straight into the final file");
    }
    {
        Option &o = p.add({"--mtime"}, Act::StoreTrue, "updatetime");
        o.describe("Set each file's modification time from the Last-modified header");
    }
    {
        Option &o = p.add({"--no-mtime"}, Act::StoreFalse, "updatetime");
        o.describe("Do not set the modification time from the Last-modified header (default)");
    }
    {
        Option &o = p.add({"--write-description"}, Act::StoreTrue, "writedescription");
        o.describe("Write the description to a .description file");
    }
    {
        Option &o = p.add({"--no-write-description"}, Act::StoreFalse, "writedescription");
        o.describe("Do not write the description (default)");
    }
    {
        Option &o = p.add({"--write-info-json"}, Act::StoreTrue, "writeinfojson");
        o.describe("Write the metadata to a .info.json file; it may hold personal details");
    }
    {
        Option &o = p.add({"--no-write-info-json"}, Act::StoreFalse, "writeinfojson");
        o.describe("Do not write the metadata (default)");
    }
    {
        Option &o = p.add({"--write-playlist-metafiles"}, Act::StoreTrue, "allow_playlist_files");
        o.describe("With --write-info-json and the like, write the playlist's files too (default)");
    }
    {
        Option &o = p.add({"--no-write-playlist-metafiles"}, Act::StoreFalse, "allow_playlist_files");
        o.describe("Write no files for the playlist itself");
    }
    {
        Option &o = p.add({"--clean-info-json", "--clean-infojson"}, Act::StoreTrue, "clean_infojson");
        o.describe("Leave internal fields such as file names out of the info JSON (default)");
    }
    {
        Option &o = p.add({"--no-clean-info-json", "--no-clean-infojson"}, Act::StoreFalse, "clean_infojson");
        o.describe("Keep every field in the info JSON");
    }
    {
        Option &o = p.add({"--write-comments", "--get-comments"}, Act::StoreTrue, "getcomments");
        o.describe("Get the comments and put them in the info JSON (also --get-comments)");
    }
    {
        Option &o = p.add({"--no-write-comments", "--no-get-comments"}, Act::StoreFalse, "getcomments");
        o.describe("Do not get comments (also --no-get-comments)");
    }
    {
        Option &o = p.add({"--load-info-json"}, Act::Store, "load_info_filename");
        o.meta("FILE");
        o.describe("Use the video information in this .info.json file");
    }
    {
        Option &o = p.add({"--cookies"}, Act::Store, "cookiefile");
        o.meta("FILE");
        o.describe("Netscape cookie file to read, and to write the cookies back to");
    }
    {
        Option &o = p.add({"--no-cookies"}, Act::StoreConst, "cookiefile");
        o.constant(V("null"));
        o.meta("FILE");
        o.describe("Read and write no cookie file (default)");
    }
    {
        Option &o = p.add({"--cookies-from-browser"}, Act::Store, "cookiesfrombrowser");
        o.meta("BROWSER[+KEYRING][:PROFILE][::CONTAINER]");
        o.describe("Read cookies from this browser's profile: brave, chrome, chromium, edge, firefox, opera, safari, vivaldi or whale");
    }
    {
        Option &o = p.add({"--no-cookies-from-browser"}, Act::StoreConst, "cookiesfrombrowser");
        o.constant(V("null"));
        o.describe("Read no browser cookies (default)");
    }
    {
        Option &o = p.add({"--cache-dir"}, Act::Store, "cachedir");
        o.meta("DIR");
        o.describe("Directory where MMRL may keep downloaded data for later runs");
    }
    {
        Option &o = p.add({"--no-cache-dir"}, Act::StoreFalse, "cachedir");
        o.describe("Keep no cache");
    }
    {
        Option &o = p.add({"--rm-cache-dir"}, Act::StoreTrue, "rm_cachedir");
        o.describe("Delete the cache");
    }
    p.group("Thumbnail Options");
    {
        Option &o = p.add({"--write-thumbnail"}, Act::WriteThumbnail, "writethumbnail");
        o.describe("Write the thumbnail to a file");
    }
    {
        Option &o = p.add({"--no-write-thumbnail"}, Act::StoreFalse, "writethumbnail");
        o.describe("Do not write the thumbnail (default)");
    }
    {
        Option &o = p.add({"--write-all-thumbnails"}, Act::StoreConst, "writethumbnail");
        o.constant(V("\"all\""));
        o.describe("Write every thumbnail to a file");
    }
    {
        Option &o = p.add({"--list-thumbnails"}, Act::StoreTrue, "list_thumbnails");
        o.describe("List the thumbnails of each video; simulates unless --no-simulate is given");
    }
    p.group("Internet Shortcut Options");
    {
        Option &o = p.add({"--write-link"}, Act::StoreTrue, "writelink");
        o.describe("Write an internet shortcut of the kind this system uses (.url, .webloc or .desktop)");
    }
    {
        Option &o = p.add({"--write-url-link"}, Act::StoreTrue, "writeurllink");
        o.describe("Write a .url internet shortcut (Windows)");
    }
    {
        Option &o = p.add({"--write-webloc-link"}, Act::StoreTrue, "writewebloclink");
        o.describe("Write a .webloc internet shortcut (macOS)");
    }
    {
        Option &o = p.add({"--write-desktop-link"}, Act::StoreTrue, "writedesktoplink");
        o.describe("Write a .desktop internet shortcut (Linux)");
    }
    p.group("Verbosity and Simulation Options");
    {
        Option &o = p.add({"-q", "--quiet"}, Act::StoreTrue, "quiet");
        o.describe("Print less; with --verbose, the log goes to standard error");
    }
    {
        Option &o = p.add({"--no-quiet"}, Act::StoreFalse, "quiet");
        o.describe("Print as usual (default)");
    }
    {
        Option &o = p.add({"--no-warnings"}, Act::StoreTrue, "no_warnings");
        o.describe("Print no warnings");
    }
    {
        Option &o = p.add({"-s", "--simulate"}, Act::StoreTrue, "simulate");
        o.describe("Download nothing and write nothing");
    }
    {
        Option &o = p.add({"--no-simulate"}, Act::StoreFalse, "simulate");
        o.describe("Download even when printing or listing options are used");
    }
    {
        Option &o = p.add({"--ignore-no-formats-error"}, Act::StoreTrue, "ignore_no_formats_error");
        o.describe("Go on when a video has no formats, e.g. to print its metadata");
    }
    {
        Option &o = p.add({"--no-ignore-no-formats-error"}, Act::StoreFalse, "ignore_no_formats_error");
        o.describe("Treat a video with no formats as an error (default)");
    }
    {
        Option &o = p.add({"--skip-download", "--no-download"}, Act::StoreTrue, "skip_download");
        o.describe("Download no video, but write the other files (also --no-download)");
    }
    {
        Option &o = p.add({"-O", "--print"}, Act::Dict, "forceprint");
        o.meta("[WHEN:]TEMPLATE");
        o.dict_keys = "pre_process|after_filter|video|before_dl|post_process|after_move|after_video|playlist";
        o.dict_default = {"video"};
        o.dict_multiple = false;
        o.dict_append = true;
        o.describe("A field name or output template to print, optionally after WHEN to print it; implies --quiet, and --simulate unless --no-simulate or a later WHEN is used");
    }
    {
        Option &o = p.add({"--print-to-file"}, Act::Dict, "print_to_file");
        o.args(2);
        o.meta("[WHEN:]TEMPLATE FILE");
        o.dict_keys = "pre_process|after_filter|video|before_dl|post_process|after_move|after_video|playlist";
        o.dict_default = {"video"};
        o.dict_multiple = false;
        o.dict_append = true;
        o.describe("Add TEMPLATE to FILE, optionally after WHEN, as --print does");
    }
    {
        Option &o = p.add({"-g", "--get-url"}, Act::StoreTrue, "geturl");
        o.hide();
    }
    {
        Option &o = p.add({"-e", "--get-title"}, Act::StoreTrue, "gettitle");
        o.hide();
    }
    {
        Option &o = p.add({"--get-id"}, Act::StoreTrue, "getid");
        o.hide();
    }
    {
        Option &o = p.add({"--get-thumbnail"}, Act::StoreTrue, "getthumbnail");
        o.hide();
    }
    {
        Option &o = p.add({"--get-description"}, Act::StoreTrue, "getdescription");
        o.hide();
    }
    {
        Option &o = p.add({"--get-duration"}, Act::StoreTrue, "getduration");
        o.hide();
    }
    {
        Option &o = p.add({"--get-filename"}, Act::StoreTrue, "getfilename");
        o.hide();
    }
    {
        Option &o = p.add({"--get-format"}, Act::StoreTrue, "getformat");
        o.hide();
    }
    {
        Option &o = p.add({"-j", "--dump-json"}, Act::StoreTrue, "dumpjson");
        o.describe("Print each video's information as JSON; simulates unless --no-simulate is given");
    }
    {
        Option &o = p.add({"-J", "--dump-single-json"}, Act::StoreTrue, "dump_single_json");
        o.describe("Print the information of each URL as one JSON document; simulates unless --no-simulate is given");
    }
    {
        Option &o = p.add({"--print-json"}, Act::StoreTrue, "print_json");
        o.hide();
    }
    {
        Option &o = p.add({"--force-write-archive", "--force-write-download-archive", "--force-download-archive"}, Act::StoreTrue, "force_write_download_archive");
        o.describe("Add entries to the download archive even with --simulate or the like (also --force-download-archive)");
    }
    {
        Option &o = p.add({"--newline"}, Act::StoreTrue, "progress_with_newline");
        o.describe("Print each progress update on a new line");
    }
    {
        Option &o = p.add({"--no-progress"}, Act::StoreTrue, "noprogress");
        o.describe("Print no progress");
    }
    {
        Option &o = p.add({"--progress"}, Act::StoreFalse, "noprogress");
        o.describe("Print progress, even with --quiet");
    }
    {
        Option &o = p.add({"--console-title"}, Act::StoreTrue, "consoletitle");
        o.describe("Show progress in the terminal's title");
    }
    {
        Option &o = p.add({"--progress-template"}, Act::Dict, "progress_template");
        o.meta("[TYPES:]TEMPLATE");
        o.dict_keys = "(download|postprocess)(-title)?";
        o.dict_default = {"download"};
        o.describe("Template for progress lines, optionally after TYPE: download, postprocess, download-title or postprocess-title");
    }
    {
        Option &o = p.add({"--progress-delta"}, Act::Store, "progress_delta");
        o.floating();
        o.meta("SECONDS");
        o.describe("Seconds between progress lines (default: 0)");
    }
    {
        Option &o = p.add({"-v", "--verbose"}, Act::StoreTrue, "verbose");
        o.describe("Print details for finding problems");
    }
    {
        Option &o = p.add({"--dump-pages"}, Act::StoreTrue, "dump_intermediate_pages");
        o.describe("Print fetched pages in base64, for finding problems");
    }
    {
        Option &o = p.add({"--write-pages"}, Act::StoreTrue, "write_pages");
        o.describe("Save fetched pages to files in the current directory, for finding problems");
    }
    {
        Option &o = p.add({"--load-pages"}, Act::StoreTrue, "load_pages");
        o.hide();
    }
    {
        Option &o = p.add({"--print-traffic"}, Act::StoreTrue, "debug_printtraffic");
        o.describe("Print the HTTP traffic");
    }
    p.group("Workarounds");
    {
        Option &o = p.add({"--encoding"}, Act::Store, "encoding");
        o.meta("ENCODING");
        o.describe("Use this text encoding");
    }
    {
        Option &o = p.add({"--legacy-server-connect"}, Act::StoreTrue, "legacy_server_connect");
        o.describe("Allow HTTPS servers that lack RFC 5746 secure renegotiation");
    }
    {
        Option &o = p.add({"--no-check-certificates"}, Act::StoreTrue, "no_check_certificate");
        o.describe("Do not check HTTPS certificates");
    }
    {
        Option &o = p.add({"--prefer-insecure", "--prefer-unsecure"}, Act::StoreTrue, "prefer_insecure");
        o.describe("Fetch video information over plain HTTP where the site allows it");
    }
    {
        Option &o = p.add({"--user-agent"}, Act::Store, "user_agent");
        o.meta("UA");
        o.hide();
    }
    {
        Option &o = p.add({"--referer"}, Act::Store, "referer");
        o.meta("URL");
        o.hide();
    }
    {
        Option &o = p.add({"--add-headers"}, Act::Dict, "headers");
        o.meta("FIELD:VALUE");
        o.dict_multiple = false;
        o.describe("An HTTP header to send, as FIELD:VALUE; can be given more than once");
    }
    {
        Option &o = p.add({"--bidi-workaround"}, Act::StoreTrue, "bidi_workaround");
        o.describe("Help terminals that can't show right-to-left text; needs bidiv or fribidi");
    }
    {
        Option &o = p.add({"--sleep-requests"}, Act::Store, "sleep_interval_requests");
        o.floating();
        o.meta("SECONDS");
        o.describe("Seconds to wait between requests while extracting");
    }
    {
        Option &o = p.add({"--sleep-interval", "--min-sleep-interval"}, Act::Store, "sleep_interval");
        o.floating();
        o.meta("SECONDS");
        o.describe("Seconds to wait before each download, or the shortest wait with --max-sleep-interval (also --min-sleep-interval)");
    }
    {
        Option &o = p.add({"--max-sleep-interval"}, Act::Store, "max_sleep_interval");
        o.floating();
        o.meta("SECONDS");
        o.describe("Longest wait before each download; needs --min-sleep-interval");
    }
    {
        Option &o = p.add({"--sleep-subtitles"}, Act::Store, "sleep_interval_subtitles");
        o.floating();
        o.meta("SECONDS");
        o.describe("Seconds to wait before each subtitle download");
    }
    p.group("Video Format Options");
    {
        Option &o = p.add({"-f", "--format"}, Act::Store, "format");
        o.meta("FORMAT");
        o.describe("Format selector; see the format selection documentation");
    }
    {
        Option &o = p.add({"-S", "--format-sort"}, Act::List, "format_sort");
        o.meta("SORTORDER");
        o.list_append = -1;
        o.describe("Sort formats by these fields; see the format sorting documentation");
    }
    {
        Option &o = p.add({"--format-sort-reset"}, Act::StoreConst, "format_sort");
        o.constant(V("[]"));
        o.describe("Forget the sort fields given so far");
    }
    {
        Option &o = p.add({"--format-sort-force", "--S-force"}, Act::StoreTrue, "format_sort_force");
        o.meta("FORMAT");
        o.describe("Let the given sort fields come before every other field (also --S-force)");
    }
    {
        Option &o = p.add({"--no-format-sort-force"}, Act::StoreFalse, "format_sort_force");
        o.meta("FORMAT");
        o.describe("Some fields come before the given sort fields (default)");
    }
    {
        Option &o = p.add({"--video-multistreams"}, Act::StoreTrue, "allow_multiple_video_streams");
        o.describe("Allow several video streams in one file");
    }
    {
        Option &o = p.add({"--no-video-multistreams"}, Act::StoreFalse, "allow_multiple_video_streams");
        o.describe("One video stream per file (default)");
    }
    {
        Option &o = p.add({"--audio-multistreams"}, Act::StoreTrue, "allow_multiple_audio_streams");
        o.describe("Allow several audio streams in one file");
    }
    {
        Option &o = p.add({"--no-audio-multistreams"}, Act::StoreFalse, "allow_multiple_audio_streams");
        o.describe("One audio stream per file (default)");
    }
    {
        Option &o = p.add({"--all-formats"}, Act::StoreConst, "format");
        o.constant(V("\"all\""));
        o.hide();
    }
    {
        Option &o = p.add({"--prefer-free-formats"}, Act::StoreTrue, "prefer_free_formats");
        o.describe("Prefer free containers, such as webm over mp4, at the same quality");
    }
    {
        Option &o = p.add({"--no-prefer-free-formats"}, Act::StoreFalse, "prefer_free_formats");
        o.describe("Give free containers no preference (default)");
    }
    {
        Option &o = p.add({"--check-formats"}, Act::StoreConst, "check_formats");
        o.constant(V("\"selected\""));
        o.describe("Choose only formats that can really be downloaded");
    }
    {
        Option &o = p.add({"--check-all-formats"}, Act::StoreTrue, "check_formats");
        o.describe("Check every format to see whether it can be downloaded");
    }
    {
        Option &o = p.add({"--no-check-formats"}, Act::StoreFalse, "check_formats");
        o.describe("Do not check whether formats can be downloaded");
    }
    {
        Option &o = p.add({"-F", "--list-formats"}, Act::StoreTrue, "listformats");
        o.describe("List the formats of each video; simulates unless --no-simulate is given");
    }
    {
        Option &o = p.add({"--list-formats-as-table"}, Act::StoreTrue, "listformats_table");
        o.hide();
    }
    {
        Option &o = p.add({"--list-formats-old", "--no-list-formats-as-table"}, Act::StoreFalse, "listformats_table");
        o.hide();
    }
    {
        Option &o = p.add({"--merge-output-format"}, Act::Store, "merge_output_format");
        o.meta("FORMAT");
        o.describe("Containers allowed for a merged file, separated by \"/\", e.g. \"mkv\" or \"mp4/mkv\"");
    }
    {
        Option &o = p.add({"--allow-unplayable-formats"}, Act::StoreTrue, "allow_unplayable_formats");
        o.hide();
    }
    {
        Option &o = p.add({"--no-allow-unplayable-formats"}, Act::StoreFalse, "allow_unplayable_formats");
        o.hide();
    }
    p.group("Subtitle Options");
    {
        Option &o = p.add({"--write-subs", "--write-srt"}, Act::StoreTrue, "writesubtitles");
        o.describe("Write subtitle files (also --write-srt)");
    }
    {
        Option &o = p.add({"--no-write-subs", "--no-write-srt"}, Act::StoreFalse, "writesubtitles");
        o.describe("Do not write subtitle files (default) (also --no-write-srt)");
    }
    {
        Option &o = p.add({"--write-auto-subs", "--write-automatic-subs"}, Act::StoreTrue, "writeautomaticsub");
        o.describe("Write automatic captions (also --write-automatic-subs)");
    }
    {
        Option &o = p.add({"--no-write-auto-subs", "--no-write-automatic-subs"}, Act::StoreFalse, "writeautomaticsub");
        o.describe("Do not write automatic captions (default) (also --no-write-automatic-subs)");
    }
    {
        Option &o = p.add({"--all-subs"}, Act::StoreTrue, "allsubtitles");
        o.hide();
    }
    {
        Option &o = p.add({"--list-subs"}, Act::StoreTrue, "listsubtitles");
        o.describe("List the subtitles of each video; simulates unless --no-simulate is given");
    }
    {
        Option &o = p.add({"--sub-format"}, Act::Store, "subtitlesformat");
        o.meta("FORMAT");
        o.describe("Subtitle format, or formats in order of preference separated by \"/\", e.g. \"srt\" or \"ass/srt/best\"");
    }
    {
        Option &o = p.add({"--sub-langs", "--srt-langs"}, Act::List, "subtitleslangs");
        o.meta("LANGS");
        o.describe("Subtitle languages, or regexes, separated by commas: e.g. \"en.*,ja\"; \"all\" takes every one and \"-live_chat\" leaves one out (also --srt-langs)");
    }
    p.group("Authentication Options");
    {
        Option &o = p.add({"-u", "--username"}, Act::Store, "username");
        o.meta("USERNAME");
        o.describe("Account name to sign in with");
    }
    {
        Option &o = p.add({"-p", "--password"}, Act::Store, "password");
        o.meta("PASSWORD");
        o.describe("Account password; asked for when left out");
    }
    {
        Option &o = p.add({"-2", "--twofactor"}, Act::Store, "twofactor");
        o.meta("TWOFACTOR");
        o.describe("Two-factor code");
    }
    {
        Option &o = p.add({"-n", "--netrc"}, Act::StoreTrue, "usenetrc");
        o.describe("Sign in with the details in .netrc");
    }
    {
        Option &o = p.add({"--netrc-location"}, Act::Store, "netrc_location");
        o.meta("PATH");
        o.describe("The .netrc file, or the directory holding it (default: ~)");
    }
    {
        Option &o = p.add({"--netrc-cmd"}, Act::Store, "netrc_cmd");
        o.meta("NETRC_CMD");
        o.describe("Command that prints the sign-in details for a site");
    }
    {
        Option &o = p.add({"--video-password"}, Act::Store, "videopassword");
        o.meta("PASSWORD");
        o.describe("Password for one video");
    }
    {
        Option &o = p.add({"--ap-mso"}, Act::Store, "ap_mso");
        o.meta("MSO");
        o.describe("Adobe Pass TV provider; not available yet");
    }
    {
        Option &o = p.add({"--ap-username"}, Act::Store, "ap_username");
        o.meta("USERNAME");
        o.describe("TV provider account name");
    }
    {
        Option &o = p.add({"--ap-password"}, Act::Store, "ap_password");
        o.meta("PASSWORD");
        o.describe("TV provider password; asked for when left out");
    }
    {
        Option &o = p.add({"--ap-list-mso"}, Act::StoreTrue, "ap_list_mso");
        o.describe("List the TV providers MMRL knows (none yet)");
    }
    {
        Option &o = p.add({"--client-certificate"}, Act::Store, "client_certificate");
        o.meta("CERTFILE");
        o.describe("Client certificate in PEM format; may include the private key");
    }
    {
        Option &o = p.add({"--client-certificate-key"}, Act::Store, "client_certificate_key");
        o.meta("KEYFILE");
        o.describe("Private key for the client certificate");
    }
    {
        Option &o = p.add({"--client-certificate-password"}, Act::Store, "client_certificate_password");
        o.meta("PASSWORD");
        o.describe("Password for an encrypted client certificate key");
    }
    p.group("Post-Processing Options");
    {
        Option &o = p.add({"-x", "--extract-audio"}, Act::StoreTrue, "extractaudio");
        o.describe("Turn video files into audio files; needs ffmpeg and ffprobe");
    }
    {
        Option &o = p.add({"--audio-format"}, Act::Store, "audioformat");
        o.meta("FORMAT");
        o.describe("Audio format for -x: best (default), aac, alac, flac, m4a, mp3, opus, vorbis or wav, or a mapping such as \"m4a>aac/mp3\"");
    }
    {
        Option &o = p.add({"--audio-quality"}, Act::Store, "audioquality");
        o.meta("QUALITY");
        o.describe("Audio quality for -x: 0 (best) to 10 (worst), or a bitrate such as 128K (default 5)");
    }
    {
        Option &o = p.add({"--remux-video"}, Act::Store, "remuxvideo");
        o.meta("FORMAT");
        o.describe("Remux into another container if needed, e.g. \"mkv\" or \"aac>m4a/mov>mp4/mkv\"");
    }
    {
        Option &o = p.add({"--recode-video"}, Act::Store, "recodevideo");
        o.meta("FORMAT");
        o.describe("Re-encode into another format if needed, in the same form as --remux-video");
    }
    {
        Option &o = p.add({"--postprocessor-args", "--ppa"}, Act::Dict, "postprocessor_args");
        o.meta("NAME:ARGS");
        o.dict_keys = "\\w+(?:\\+\\w+)?";
        o.dict_default = {"default-compat"};
        o.dict_process = Option::DictProcess::Split;
        o.dict_multiple = false;
        o.describe("Arguments for the post-processors, as NAME:ARGS; ffmpeg_i and ffmpeg_o pick input and output arguments (also --ppa)");
    }
    {
        Option &o = p.add({"-k", "--keep-video"}, Act::StoreTrue, "keepvideo");
        o.describe("Keep the video file after post-processing");
    }
    {
        Option &o = p.add({"--no-keep-video"}, Act::StoreFalse, "keepvideo");
        o.describe("Delete the video file after post-processing (default)");
    }
    {
        Option &o = p.add({"--post-overwrites"}, Act::StoreFalse, "nopostoverwrites");
        o.describe("Overwrite post-processed files (default)");
    }
    {
        Option &o = p.add({"--no-post-overwrites"}, Act::StoreTrue, "nopostoverwrites");
        o.describe("Keep post-processed files that are already there");
    }
    {
        Option &o = p.add({"--embed-subs"}, Act::StoreTrue, "embedsubtitles");
        o.describe("Embed subtitles in the video (mp4, webm and mkv)");
    }
    {
        Option &o = p.add({"--no-embed-subs"}, Act::StoreFalse, "embedsubtitles");
        o.describe("Do not embed subtitles (default)");
    }
    {
        Option &o = p.add({"--embed-thumbnail"}, Act::StoreTrue, "embedthumbnail");
        o.describe("Embed the thumbnail as cover art");
    }
    {
        Option &o = p.add({"--no-embed-thumbnail"}, Act::StoreFalse, "embedthumbnail");
        o.describe("Do not embed the thumbnail (default)");
    }
    {
        Option &o = p.add({"--embed-metadata", "--add-metadata"}, Act::StoreTrue, "addmetadata");
        o.describe("Embed metadata, and chapters and the info JSON when there are any (also --add-metadata)");
    }
    {
        Option &o = p.add({"--no-embed-metadata", "--no-add-metadata"}, Act::StoreFalse, "addmetadata");
        o.describe("Do not embed metadata (default) (also --no-add-metadata)");
    }
    {
        Option &o = p.add({"--embed-chapters", "--add-chapters"}, Act::StoreTrue, "addchapters");
        o.describe("Add chapter markers (also --add-chapters)");
    }
    {
        Option &o = p.add({"--no-embed-chapters", "--no-add-chapters"}, Act::StoreFalse, "addchapters");
        o.describe("Do not add chapter markers (default) (also --no-add-chapters)");
    }
    {
        Option &o = p.add({"--embed-info-json"}, Act::StoreTrue, "embed_infojson");
        o.describe("Attach the info JSON to mkv and mka files");
    }
    {
        Option &o = p.add({"--no-embed-info-json"}, Act::StoreFalse, "embed_infojson");
        o.describe("Do not attach the info JSON");
    }
    {
        Option &o = p.add({"--metadata-from-title"}, Act::Store, "metafromtitle");
        o.meta("FORMAT");
        o.hide();
    }
    {
        Option &o = p.add({"--parse-metadata"}, Act::Dict, "parse_metadata");
        o.meta("[WHEN:]FROM:TO");
        o.dict_keys = "pre_process|after_filter|video|before_dl|post_process|after_move|after_video|playlist";
        o.dict_default = {"pre_process"};
        o.dict_multiple = false;
        o.dict_append = true;
        o.describe("Fill fields from other fields, as FROM:TO, optionally after WHEN");
    }
    {
        Option &o = p.add({"--replace-in-metadata"}, Act::Dict, "parse_metadata");
        o.args(3);
        o.meta("[WHEN:]FIELDS REGEX REPLACE");
        o.dict_keys = "pre_process|after_filter|video|before_dl|post_process|after_move|after_video|playlist";
        o.dict_default = {"pre_process"};
        o.dict_multiple = false;
        o.dict_append = true;
        o.describe("Replace REGEX with REPLACE in the comma-separated FIELDS, optionally after WHEN");
    }
    {
        Option &o = p.add({"--xattrs", "--xattr"}, Act::StoreTrue, "xattrs");
        o.describe("Write metadata to the file's extended attributes");
    }
    {
        Option &o = p.add({"--concat-playlist"}, Act::Store, "concat_playlist");
        o.one_of({"never", "always", "multi_video"});
        o.meta("POLICY");
        o.describe("Join the videos of a playlist into one: never, always or multi_video (default)");
    }
    {
        Option &o = p.add({"--fixup"}, Act::Store, "fixup");
        o.one_of({"never", "ignore", "warn", "detect_or_warn", "force"});
        o.meta("POLICY");
        o.describe("Fix known problems in files: never, warn, detect_or_warn (default) or force");
    }
    {
        Option &o = p.add({"--ffmpeg-location"}, Act::Store, "ffmpeg_location");
        o.meta("PATH");
        o.describe("Where ffmpeg is: the program or its directory");
    }
    {
        Option &o = p.add({"--exec"}, Act::Dict, "exec_cmd");
        o.meta("[WHEN:]CMD");
        o.dict_keys = "pre_process|after_filter|video|before_dl|post_process|after_move|after_video|playlist";
        o.dict_default = {"after_move"};
        o.dict_multiple = false;
        o.dict_append = true;
        o.describe("Run a command, optionally after WHEN (default after_move); fields such as {} or %(filepath,_filename|)q fill in");
    }
    {
        Option &o = p.add({"--no-exec"}, Act::StoreConst, "exec_cmd");
        o.constant(V("{}"));
        o.describe("Forget every --exec given so far");
    }
    {
        Option &o = p.add({"--exec-before-download"}, Act::Append, "exec_before_dl_cmd");
        o.meta("CMD");
        o.hide();
    }
    {
        Option &o = p.add({"--no-exec-before-download"}, Act::StoreConst, "exec_before_dl_cmd");
        o.constant(V("null"));
        o.hide();
    }
    {
        Option &o = p.add({"--convert-subs", "--convert-sub", "--convert-subtitles"}, Act::Store, "convertsubtitles");
        o.meta("FORMAT");
        o.describe("Convert subtitles to ass, lrc, srt or vtt (also --convert-subtitles)");
    }
    {
        Option &o = p.add({"--convert-thumbnails"}, Act::Store, "convertthumbnails");
        o.meta("FORMAT");
        o.describe("Convert thumbnails to jpg, png or webp, or a mapping such as \"webp>jpg\"");
    }
    {
        Option &o = p.add({"--split-chapters", "--split-tracks"}, Act::StoreTrue, "split_chapters");
        o.describe("Split the video into one file per chapter, named by the \"chapter:\" template (also --split-tracks)");
    }
    {
        Option &o = p.add({"--no-split-chapters", "--no-split-tracks"}, Act::StoreFalse, "split_chapters");
        o.describe("Do not split the video by chapters (default) (also --no-split-tracks)");
    }
    {
        Option &o = p.add({"--remove-chapters"}, Act::Append, "remove_chapters");
        o.meta("REGEX");
        o.describe("Remove chapters whose title matches this regex, or with a leading \"*\", time ranges; can be given more than once");
    }
    {
        Option &o = p.add({"--no-remove-chapters"}, Act::StoreConst, "remove_chapters");
        o.constant(V("null"));
        o.describe("Remove no chapters (default)");
    }
    {
        Option &o = p.add({"--force-keyframes-at-cuts"}, Act::StoreTrue, "force_keyframes_at_cuts");
        o.describe("Re-encode at cuts so they fall exactly where asked; slow, and may lose some quality");
    }
    {
        Option &o = p.add({"--no-force-keyframes-at-cuts"}, Act::StoreFalse, "force_keyframes_at_cuts");
        o.describe("Cut at the nearest keyframes (default)");
    }
    {
        Option &o = p.add({"--use-postprocessor"}, Act::List, "add_postprocessors");
        o.meta("NAME[:ARGS]");
        o.list_split = false;
        o.list_postprocessor = true;
        o.describe("A plugin post-processor by name, with ARGS as NAME=VALUE separated by \";\"; \"when\" picks the stage");
    }
    p.group("SponsorBlock Options");
    {
        Option &o = p.add({"--sponsorblock-mark"}, Act::Set, "sponsorblock_mark");
        o.meta("CATS");
        o.set_allowed = {"chapter", "filler", "hook", "interaction", "intro", "music_offtopic", "outro", "poi_highlight", "preview", "selfpromo", "sponsor"};
        o.set_aliases.push_back({"default", {"all"}});
        o.describe("SponsorBlock categories to make chapters for, separated by commas: sponsor, intro, outro, selfpromo, preview, filler, interaction, music_offtopic, hook, poi_highlight, chapter, all or default; \"-cat\" leaves one out");
    }
    {
        Option &o = p.add({"--sponsorblock-remove"}, Act::Set, "sponsorblock_remove");
        o.meta("CATS");
        o.set_allowed = {"filler", "hook", "interaction", "intro", "music_offtopic", "outro", "preview", "selfpromo", "sponsor"};
        o.set_aliases.push_back({"default", {"all", "-filler"}});
        o.describe("SponsorBlock categories to cut out, as for --sponsorblock-mark; \"default\" means all but filler, and poi_highlight and chapter can't be cut");
    }
    {
        Option &o = p.add({"--sponsorblock-chapter-title"}, Act::Store, "sponsorblock_chapter_title");
        o.meta("TEMPLATE");
        o.describe("Output template for SponsorBlock chapter titles, with start_time, end_time, category, categories, name and category_names (default: \"[SponsorBlock]: %(category_names)l\")");
    }
    {
        Option &o = p.add({"--no-sponsorblock"}, Act::StoreTrue, "no_sponsorblock");
        o.describe("Turn off --sponsorblock-mark and --sponsorblock-remove");
    }
    {
        Option &o = p.add({"--sponsorblock-api"}, Act::Store, "sponsorblock_api");
        o.meta("URL");
        o.describe("SponsorBlock server (default: https://sponsor.ajay.app)");
    }
    p.group("Extractor Options");
    {
        Option &o = p.add({"--extractor-retries"}, Act::Store, "extractor_retries");
        o.meta("RETRIES");
        o.describe("How many times to retry known adapter errors (default is 3), or \"infinite\"");
    }
    {
        Option &o = p.add({"--allow-dynamic-mpd", "--no-ignore-dynamic-mpd"}, Act::StoreTrue, "dynamic_mpd");
        o.describe("Process dynamic DASH manifests (default) (also --no-ignore-dynamic-mpd)");
    }
    {
        Option &o = p.add({"--ignore-dynamic-mpd", "--no-allow-dynamic-mpd"}, Act::StoreFalse, "dynamic_mpd");
        o.describe("Do not process dynamic DASH manifests (also --no-allow-dynamic-mpd)");
    }
    {
        Option &o = p.add({"--hls-split-discontinuity"}, Act::StoreTrue, "hls_split_discontinuity");
        o.describe("Split HLS playlists into separate formats at discontinuities such as ad breaks");
    }
    {
        Option &o = p.add({"--no-hls-split-discontinuity"}, Act::StoreFalse, "hls_split_discontinuity");
        o.describe("Keep HLS playlists whole at discontinuities (default)");
    }
    {
        Option &o = p.add({"--extractor-args"}, Act::Dict, "extractor_args");
        o.meta("IE_KEY:ARGS");
        o.dict_process = Option::DictProcess::ExtractorArgs;
        o.dict_multiple = false;
        o.describe("Arguments for one adapter, as KEY:ARGS; can be given more than once");
    }
    p.group("");
    {
        Option &o = p.add({"--xattr-set-filesize"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--dump-user-agent"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--youtube-include-dash-manifest"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--no-youtube-skip-dash-manifest"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--youtube-skip-dash-manifest"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--no-youtube-include-dash-manifest"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--youtube-include-hls-manifest"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--no-youtube-skip-hls-manifest"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--youtube-skip-hls-manifest"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--no-youtube-include-hls-manifest"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--youtube-print-sig-code"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--sponskrub"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--no-sponskrub"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--sponskrub-cut"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--no-sponskrub-cut"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--sponskrub-force"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--no-sponskrub-force"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--prefer-avconv"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--no-prefer-ffmpeg"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--prefer-ffmpeg"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--no-prefer-avconv"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"-C"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--call-home"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--no-call-home"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--include-ads"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--no-include-ads"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--write-annotations"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--no-write-annotations"}, Act::Deprecated, "");
        o.hide();
    }
    {
        Option &o = p.add({"--sponskrub-location"}, Act::Deprecated, "");
        o.has_value = true;
        o.meta("ARG");
        o.hide();
    }
    {
        Option &o = p.add({"--sponskrub-args"}, Act::Deprecated, "");
        o.has_value = true;
        o.meta("ARG");
        o.hide();
    }
    {
        Option &o = p.add({"--cn-verification-proxy"}, Act::Deprecated, "");
        o.has_value = true;
        o.meta("ARG");
        o.hide();
    }

    p.set_default("list_extractors", V("false"));
    p.set_default("list_extractor_descriptions", V("false"));
    p.set_default("allowed_extractors", V("[]"));
    p.set_default("force_generic_extractor", V("false"));
    p.set_default("plugin_dirs", V("[\"default\"]"));
    p.set_default("js_runtimes", V("[\"deno\"]"));
    p.set_default("remote_components", V("[]"));
    p.set_default("extract_flat", V("false"));
    p.set_default("mark_watched", V("false"));
    p.set_default("color", V("{}"));
    p.set_default("compat_opts", V("[]"));
    p.set_default("list_impersonate_targets", V("false"));
    p.set_default("enable_file_urls", V("false"));
    p.set_default("geo_bypass", V("\"default\""));
    p.set_default("playliststart", V("1"));
    p.set_default("noplaylist", V("false"));
    p.set_default("break_on_existing", V("false"));
    p.set_default("break_on_reject", V("false"));
    p.set_default("break_per_url", V("false"));
    p.set_default("usenetrc", V("false"));
    p.set_default("ap_list_mso", V("false"));
    p.set_default("format_sort", V("[]"));
    p.set_default("format_sort_force", V("false"));
    p.set_default("prefer_free_formats", V("false"));
    p.set_default("listformats_table", V("true"));
    p.set_default("allow_unplayable_formats", V("false"));
    p.set_default("writesubtitles", V("false"));
    p.set_default("writeautomaticsub", V("false"));
    p.set_default("allsubtitles", V("false"));
    p.set_default("listsubtitles", V("false"));
    p.set_default("subtitlesformat", V("\"best\""));
    p.set_default("subtitleslangs", V("[]"));
    p.set_default("concurrent_fragment_downloads", V("1"));
    p.set_default("retries", V("10"));
    p.set_default("file_access_retries", V("3"));
    p.set_default("fragment_retries", V("10"));
    p.set_default("retry_sleep", V("{}"));
    p.set_default("skip_unavailable_fragments", V("true"));
    p.set_default("keep_fragments", V("false"));
    p.set_default("buffersize", V("\"1024\""));
    p.set_default("noresizebuffer", V("false"));
    p.set_default("test", V("false"));
    p.set_default("external_downloader", V("{}"));
    p.set_default("external_downloader_args", V("{}"));
    p.set_default("legacy_server_connect", V("false"));
    p.set_default("no_check_certificate", V("false"));
    p.set_default("headers", V("{}"));
    p.set_default("sleep_interval_subtitles", V("0"));
    p.set_default("no_warnings", V("false"));
    p.set_default("ignore_no_formats_error", V("false"));
    p.set_default("skip_download", V("false"));
    p.set_default("forceprint", V("{}"));
    p.set_default("print_to_file", V("{}"));
    p.set_default("geturl", V("false"));
    p.set_default("gettitle", V("false"));
    p.set_default("getid", V("false"));
    p.set_default("getthumbnail", V("false"));
    p.set_default("getdescription", V("false"));
    p.set_default("getduration", V("false"));
    p.set_default("getfilename", V("false"));
    p.set_default("getformat", V("false"));
    p.set_default("dumpjson", V("false"));
    p.set_default("dump_single_json", V("false"));
    p.set_default("print_json", V("false"));
    p.set_default("force_write_download_archive", V("false"));
    p.set_default("progress_with_newline", V("false"));
    p.set_default("consoletitle", V("false"));
    p.set_default("progress_template", V("{}"));
    p.set_default("progress_delta", V("0"));
    p.set_default("verbose", V("false"));
    p.set_default("dump_intermediate_pages", V("false"));
    p.set_default("write_pages", V("false"));
    p.set_default("load_pages", V("false"));
    p.set_default("debug_printtraffic", V("false"));
    p.set_default("useid", V("false"));
    p.set_default("paths", V("{}"));
    p.set_default("outtmpl", V("{}"));
    p.set_default("outtmpl_na_placeholder", V("\"NA\""));
    p.set_default("autonumber_start", V("1"));
    p.set_default("restrictfilenames", V("false"));
    p.set_default("trim_file_name", V("0"));
    p.set_default("continue_dl", V("true"));
    p.set_default("nopart", V("false"));
    p.set_default("writedescription", V("false"));
    p.set_default("getcomments", V("false"));
    p.set_default("writethumbnail", V("false"));
    p.set_default("list_thumbnails", V("false"));
    p.set_default("writelink", V("false"));
    p.set_default("writeurllink", V("false"));
    p.set_default("writewebloclink", V("false"));
    p.set_default("writedesktoplink", V("false"));
    p.set_default("extractaudio", V("false"));
    p.set_default("audioformat", V("\"best\""));
    p.set_default("audioquality", V("\"5\""));
    p.set_default("postprocessor_args", V("{}"));
    p.set_default("keepvideo", V("false"));
    p.set_default("nopostoverwrites", V("false"));
    p.set_default("embedsubtitles", V("false"));
    p.set_default("embedthumbnail", V("false"));
    p.set_default("addmetadata", V("false"));
    p.set_default("parse_metadata", V("{}"));
    p.set_default("xattrs", V("false"));
    p.set_default("concat_playlist", V("\"multi_video\""));
    p.set_default("exec_cmd", V("{}"));
    p.set_default("split_chapters", V("false"));
    p.set_default("force_keyframes_at_cuts", V("false"));
    p.set_default("add_postprocessors", V("[]"));
    p.set_default("sponsorblock_mark", V("[]"));
    p.set_default("sponsorblock_remove", V("[]"));
    p.set_default("sponsorblock_chapter_title", V("\"[SponsorBlock]: %(category_names)l\""));
    p.set_default("no_sponsorblock", V("false"));
    p.set_default("sponsorblock_api", V("\"https://sponsor.ajay.app\""));
    p.set_default("extractor_retries", V("3"));
    p.set_default("dynamic_mpd", V("true"));
    p.set_default("hls_split_discontinuity", V("false"));
    p.set_default("extractor_args", V("{}"));
}

}  // namespace mmrl::cli
