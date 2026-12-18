# Options

Every option of yt-dlp 2026.12.12 and what `mmrl` does with it. `mmrl` takes them all, under the
same names, with the same defaults, checks and error messages, and reads `mmrl.conf` files where yt-dlp reads
`yt-dlp.conf`.

- **Same**: works as in yt-dlp, checked against yt-dlp by the command line tests.
- **Differs**: works, with the difference given.
- **Not yet**: read and checked, but nothing is done with it yet. The milestone in the note brings it.
- **Not planned**: see the note.

Of 292 options: 193 same, 10 differ, 79 not yet, 10 not planned.

This page is written by `tests/tools/gen_options_doc.py`; change the table there.

## General Options

| Option | mmrl | Notes |
| --- | --- | --- |
| `-h`, `--help` | Same |  |
| `--version` | Same |  |
| `-U`, `--update` | Differs | Accepted; mmrl does not update itself. Update it the way you installed it (milestone 9). |
| `--no-update` | Differs | Accepted; mmrl does not update itself. Update it the way you installed it (milestone 9). |
| `--update-to` | Differs | Accepted; mmrl does not update itself. Update it the way you installed it (milestone 9). |
| `-i`, `--ignore-errors` | Same |  |
| `--no-abort-on-error` | Same |  |
| `--abort-on-error`, `--no-ignore-errors` | Same |  |
| `--list-extractors` | Differs | Lists the Lua adapters mmrl found. |
| `--extractor-descriptions` | Differs | Lists the Lua adapters mmrl found. |
| `--use-extractors`, `--ies` | Not yet | Read and checked; every adapter is used for now (milestone 9). |
| `--force-generic-extractor` | Not yet | Read and checked; the matching adapter is always used (milestone 9). |
| `--default-search` | Not yet | Read and checked; plain words are not searched yet (milestone 9). |
| `--ignore-config`, `--no-config` | Same |  |
| `--no-config-locations` | Same |  |
| `--config-locations` | Same |  |
| `--plugin-dirs` | Same |  |
| `--no-plugin-dirs` | Same |  |
| `--js-runtimes` | Not planned | Needs a JavaScript runtime, which needs a decision first (milestone 9). |
| `--no-js-runtimes` | Not planned | Needs a JavaScript runtime, which needs a decision first (milestone 9). |
| `--remote-components` | Not planned | Needs a JavaScript runtime, which needs a decision first (milestone 9). |
| `--no-remote-components` | Not planned | Needs a JavaScript runtime, which needs a decision first (milestone 9). |
| `--flat-playlist` | Same |  |
| `--no-flat-playlist` | Same |  |
| `--live-from-start` | Same |  |
| `--no-live-from-start` | Same |  |
| `--wait-for-video` | Not yet | Read and checked (7d). |
| `--no-wait-for-video` | Not yet | Read and checked (7d). |
| `--mark-watched` | Not yet | Read and checked (milestone 9). |
| `--no-mark-watched` | Not yet | Read and checked (milestone 9). |
| `--no-colors`, `--no-colours` | Not yet | Read and checked; output has no colors yet (7d). |
| `--color` | Not yet | Read and checked; output has no colors yet (7d). |
| `--compat-options` | Differs | Every name is accepted; the ones that change what mmrl does are listed in the roadmap. |
| `--alias` | Same |  |
| `-t`, `--preset-alias` | Same |  |

## Network Options

| Option | mmrl | Notes |
| --- | --- | --- |
| `--proxy` | Same |  |
| `--socket-timeout` | Same |  |
| `--source-address` | Not yet | Read and checked; requests do not bind an address yet (milestone 8). |
| `--impersonate` | Not planned | Read and checked; mmrl does not imitate a browser's TLS (see the roadmap). |
| `--list-impersonate-targets` | Not planned | Lists no targets: mmrl does not imitate a browser's TLS. |
| `-4`, `--force-ipv4` | Not yet | Read and checked; requests do not bind an address yet (milestone 8). |
| `-6`, `--force-ipv6` | Not yet | Read and checked; requests do not bind an address yet (milestone 8). |
| `--enable-file-urls` | Not yet | Read and checked; file:// URLs are not opened yet (milestone 8). |

## Geo-restriction

| Option | mmrl | Notes |
| --- | --- | --- |
| `--geo-verification-proxy` | Not yet | Read and checked (milestone 8). |
| `--xff` | Differs | Only "default" and "never": mmrl does not forge location headers. |
| `--geo-bypass` | Differs | Same as `--xff default`: mmrl does not forge location headers. |
| `--no-geo-bypass` | Same | mmrl never forges location headers, so this changes nothing. |
| `--geo-bypass-country` | Not planned | Refused: mmrl does not forge location headers. |
| `--geo-bypass-ip-block` | Not planned | Refused: mmrl does not forge location headers. |

## Video Selection

| Option | mmrl | Notes |
| --- | --- | --- |
| `--playlist-start` | Same |  |
| `--playlist-end` | Same |  |
| `-I`, `--playlist-items` | Same |  |
| `--match-title` | Same |  |
| `--reject-title` | Same |  |
| `--min-filesize` | Same |  |
| `--max-filesize` | Same |  |
| `--date` | Same |  |
| `--datebefore` | Same |  |
| `--dateafter` | Same |  |
| `--min-views` | Same |  |
| `--max-views` | Same |  |
| `--match-filters` | Same |  |
| `--no-match-filters` | Same |  |
| `--break-match-filters` | Same |  |
| `--no-break-match-filters` | Same |  |
| `--no-playlist` | Not yet | Read and checked; adapters are not told yet (milestone 9). |
| `--yes-playlist` | Not yet | Read and checked; adapters are not told yet (milestone 9). |
| `--age-limit` | Same |  |
| `--download-archive` | Same |  |
| `--no-download-archive` | Same |  |
| `--max-downloads` | Same |  |
| `--break-on-existing` | Same |  |
| `--no-break-on-existing` | Same |  |
| `--break-on-reject` | Same |  |
| `--break-per-input` | Same |  |
| `--no-break-per-input` | Same |  |
| `--skip-playlist-after-errors` | Same |  |

## Download Options

| Option | mmrl | Notes |
| --- | --- | --- |
| `-N`, `--concurrent-fragments` | Not yet | Read and checked; fragments are downloaded one at a time (7d). |
| `-r`, `--limit-rate`, `--rate-limit` | Same |  |
| `--throttled-rate` | Not yet | Read and checked (7d). |
| `-R`, `--retries` | Same |  |
| `--file-access-retries` | Not yet | Read and checked (7d). |
| `--fragment-retries` | Same |  |
| `--retry-sleep` | Not yet | Read and checked; retries do not sleep yet (7d). |
| `--skip-unavailable-fragments`, `--no-abort-on-unavailable-fragments` | Same |  |
| `--abort-on-unavailable-fragments`, `--no-skip-unavailable-fragments` | Same |  |
| `--keep-fragments` | Not yet | Read and checked; fragments are always deleted (7d). |
| `--no-keep-fragments` | Not yet | Read and checked; fragments are always deleted (7d). |
| `--buffer-size` | Not yet | Read and checked (7d). |
| `--resize-buffer` | Not yet | Read and checked (7d). |
| `--no-resize-buffer` | Not yet | Read and checked (7d). |
| `--http-chunk-size` | Same |  |
| `--test` | Not yet | Read and checked (7d). |
| `--playlist-reverse` | Same |  |
| `--no-playlist-reverse` | Same |  |
| `--playlist-random` | Same |  |
| `--lazy-playlist` | Same |  |
| `--no-lazy-playlist` | Same |  |
| `--hls-prefer-native` | Not yet | Read and checked; mmrl always downloads HLS itself (7d). |
| `--hls-prefer-ffmpeg` | Not yet | Read and checked; mmrl always downloads HLS itself (7d). |
| `--hls-use-mpegts` | Not yet | Read and checked (7d). |
| `--no-hls-use-mpegts` | Not yet | Read and checked (7d). |
| `--download-sections` | Not yet | Read and checked; whole files are downloaded (7d). |
| `--downloader`, `--external-downloader` | Not yet | Read and checked; mmrl always downloads itself (7d). |
| `--downloader-args`, `--external-downloader-args` | Not yet | Read and checked (7d). |

## Filesystem Options

| Option | mmrl | Notes |
| --- | --- | --- |
| `-a`, `--batch-file` | Same |  |
| `--no-batch-file` | Same |  |
| `--id` | Not yet | Read and checked (7d). |
| `-P`, `--paths` | Same |  |
| `-o`, `--output` | Same |  |
| `--output-na-placeholder` | Same |  |
| `--autonumber-size` | Same |  |
| `--autonumber-start` | Same |  |
| `--restrict-filenames` | Same |  |
| `--no-restrict-filenames` | Same |  |
| `--windows-filenames` | Same |  |
| `--no-windows-filenames` | Same |  |
| `--trim-filenames`, `--trim-file-names` | Not yet | Read and checked; names are not shortened yet (7d). |
| `-w`, `--no-overwrites` | Same |  |
| `--force-overwrites`, `--yes-overwrites` | Same |  |
| `--no-force-overwrites` | Same |  |
| `-c`, `--continue` | Same |  |
| `--no-continue` | Same |  |
| `--part` | Same |  |
| `--no-part` | Same |  |
| `--mtime` | Not yet | Read and checked; files keep the time they were written (7d). |
| `--no-mtime` | Not yet | Read and checked; files keep the time they were written (7d). |
| `--write-description` | Same |  |
| `--no-write-description` | Same |  |
| `--write-info-json` | Same |  |
| `--no-write-info-json` | Same |  |
| `--write-playlist-metafiles` | Same |  |
| `--no-write-playlist-metafiles` | Same |  |
| `--clean-info-json`, `--clean-infojson` | Same |  |
| `--no-clean-info-json`, `--no-clean-infojson` | Same |  |
| `--write-comments`, `--get-comments` | Same |  |
| `--no-write-comments`, `--no-get-comments` | Same |  |
| `--load-info-json` | Same |  |
| `--cookies` | Not yet | Read and checked (milestone 8). |
| `--no-cookies` | Not yet | Read and checked (milestone 8). |
| `--cookies-from-browser` | Not yet | Read and checked (milestone 8). |
| `--no-cookies-from-browser` | Not yet | Read and checked (milestone 8). |
| `--cache-dir` | Not yet | Read and checked; mmrl keeps no cache yet (milestone 9). |
| `--no-cache-dir` | Not yet | Read and checked; mmrl keeps no cache yet (milestone 9). |
| `--rm-cache-dir` | Not yet | Accepted; mmrl keeps no cache yet (milestone 9). |

## Thumbnail Options

| Option | mmrl | Notes |
| --- | --- | --- |
| `--write-thumbnail` | Same |  |
| `--no-write-thumbnail` | Same |  |
| `--write-all-thumbnails` | Same |  |
| `--list-thumbnails` | Same |  |

## Internet Shortcut Options

| Option | mmrl | Notes |
| --- | --- | --- |
| `--write-link` | Same |  |
| `--write-url-link` | Same |  |
| `--write-webloc-link` | Same |  |
| `--write-desktop-link` | Same |  |

## Verbosity and Simulation Options

| Option | mmrl | Notes |
| --- | --- | --- |
| `-q`, `--quiet` | Same |  |
| `--no-quiet` | Same |  |
| `--no-warnings` | Same |  |
| `-s`, `--simulate` | Same |  |
| `--no-simulate` | Same |  |
| `--ignore-no-formats-error` | Same |  |
| `--no-ignore-no-formats-error` | Same |  |
| `--skip-download`, `--no-download` | Same |  |
| `-O`, `--print` | Same |  |
| `--print-to-file` | Same |  |
| `-g`, `--get-url` | Same |  |
| `-e`, `--get-title` | Same |  |
| `--get-id` | Same |  |
| `--get-thumbnail` | Same |  |
| `--get-description` | Same |  |
| `--get-duration` | Same |  |
| `--get-filename` | Same |  |
| `--get-format` | Same |  |
| `-j`, `--dump-json` | Same |  |
| `-J`, `--dump-single-json` | Same |  |
| `--print-json` | Same |  |
| `--force-write-archive`, `--force-write-download-archive`, `--force-download-archive` | Same |  |
| `--newline` | Same |  |
| `--no-progress` | Same |  |
| `--progress` | Same |  |
| `--console-title` | Not yet | Read and checked (7d). |
| `--progress-template` | Same |  |
| `--progress-delta` | Same |  |
| `-v`, `--verbose` | Same |  |
| `--dump-pages` | Not yet | Read and checked (milestone 9). |
| `--write-pages` | Not yet | Read and checked (milestone 9). |
| `--load-pages` | Not yet | Read and checked (milestone 9). |
| `--print-traffic` | Not yet | Read and checked (7d). |

## Workarounds

| Option | mmrl | Notes |
| --- | --- | --- |
| `--encoding` | Not yet | Read and checked; output is always UTF-8 (7d). |
| `--legacy-server-connect` | Not yet | Read and checked (milestone 8). |
| `--no-check-certificates` | Not yet | Read and checked; certificates are always checked for now (milestone 8). |
| `--prefer-insecure`, `--prefer-unsecure` | Not yet | Read and checked (milestone 9, with the adapters that offer it). |
| `--user-agent` | Same |  |
| `--referer` | Same |  |
| `--add-headers` | Same |  |
| `--bidi-workaround` | Not yet | Read and checked (7d). |
| `--sleep-requests` | Not yet | Read and checked; requests are not spaced out yet (7d). |
| `--sleep-interval`, `--min-sleep-interval` | Same |  |
| `--max-sleep-interval` | Same |  |
| `--sleep-subtitles` | Not yet | Read and checked (7d). |

## Video Format Options

| Option | mmrl | Notes |
| --- | --- | --- |
| `-f`, `--format` | Same |  |
| `-S`, `--format-sort` | Same |  |
| `--format-sort-reset` | Same |  |
| `--format-sort-force`, `--S-force` | Same |  |
| `--no-format-sort-force` | Same |  |
| `--video-multistreams` | Same |  |
| `--no-video-multistreams` | Same |  |
| `--audio-multistreams` | Same |  |
| `--no-audio-multistreams` | Same |  |
| `--all-formats` | Same |  |
| `--prefer-free-formats` | Same |  |
| `--no-prefer-free-formats` | Same |  |
| `--check-formats` | Not yet | Read and checked; formats are not tested before choosing (7d). |
| `--check-all-formats` | Not yet | Read and checked; formats are not tested before choosing (7d). |
| `--no-check-formats` | Not yet | Read and checked; formats are not tested before choosing (7d). |
| `-F`, `--list-formats` | Same |  |
| `--list-formats-as-table` | Same |  |
| `--list-formats-old`, `--no-list-formats-as-table` | Same |  |
| `--merge-output-format` | Same |  |
| `--allow-unplayable-formats` | Not planned | Refused in spirit: these are DRM formats, which mmrl does not handle. |
| `--no-allow-unplayable-formats` | Not planned | Refused in spirit: these are DRM formats, which mmrl does not handle. |

## Subtitle Options

| Option | mmrl | Notes |
| --- | --- | --- |
| `--write-subs`, `--write-srt` | Same |  |
| `--no-write-subs`, `--no-write-srt` | Same |  |
| `--write-auto-subs`, `--write-automatic-subs` | Same |  |
| `--no-write-auto-subs`, `--no-write-automatic-subs` | Same |  |
| `--all-subs` | Same |  |
| `--list-subs` | Same |  |
| `--sub-format` | Same |  |
| `--sub-langs`, `--srt-langs` | Same |  |

## Authentication Options

| Option | mmrl | Notes |
| --- | --- | --- |
| `-u`, `--username` | Not yet | Read and checked (milestone 8). |
| `-p`, `--password` | Not yet | Read and checked (milestone 8). |
| `-2`, `--twofactor` | Not yet | Read and checked (milestone 8). |
| `-n`, `--netrc` | Not yet | Read and checked (milestone 8). |
| `--netrc-location` | Not yet | Read and checked (milestone 8). |
| `--netrc-cmd` | Not yet | Read and checked (milestone 8). |
| `--video-password` | Not yet | Read and checked (milestone 8). |
| `--ap-mso` | Not yet | Refused for now: TV provider sign-in (milestone 8). |
| `--ap-username` | Not yet | Read and checked (milestone 8). |
| `--ap-password` | Not yet | Read and checked (milestone 8). |
| `--ap-list-mso` | Not yet | Lists no providers yet (milestone 8). |
| `--client-certificate` | Not yet | Read and checked (milestone 8). |
| `--client-certificate-key` | Not yet | Read and checked (milestone 8). |
| `--client-certificate-password` | Not yet | Read and checked (milestone 8). |

## Post-Processing Options

| Option | mmrl | Notes |
| --- | --- | --- |
| `-x`, `--extract-audio` | Same |  |
| `--audio-format` | Same |  |
| `--audio-quality` | Same |  |
| `--remux-video` | Same |  |
| `--recode-video` | Same |  |
| `--postprocessor-args`, `--ppa` | Same |  |
| `-k`, `--keep-video` | Same |  |
| `--no-keep-video` | Same |  |
| `--post-overwrites` | Same |  |
| `--no-post-overwrites` | Same |  |
| `--embed-subs` | Same |  |
| `--no-embed-subs` | Same |  |
| `--embed-thumbnail` | Same |  |
| `--no-embed-thumbnail` | Same |  |
| `--embed-metadata`, `--add-metadata` | Same |  |
| `--no-embed-metadata`, `--no-add-metadata` | Same |  |
| `--embed-chapters`, `--add-chapters` | Same |  |
| `--no-embed-chapters`, `--no-add-chapters` | Same |  |
| `--embed-info-json` | Same |  |
| `--no-embed-info-json` | Same |  |
| `--metadata-from-title` | Same |  |
| `--parse-metadata` | Same |  |
| `--replace-in-metadata` | Same |  |
| `--xattrs`, `--xattr` | Same |  |
| `--concat-playlist` | Same |  |
| `--fixup` | Same |  |
| `--ffmpeg-location` | Same |  |
| `--exec` | Differs | Same commands and stages. post_process runs after mmrl has moved the file, and before_dl runs before the files beside the video are written; yt-dlp does both the other way round. |
| `--no-exec` | Differs | Same commands and stages. post_process runs after mmrl has moved the file, and before_dl runs before the files beside the video are written; yt-dlp does both the other way round. |
| `--exec-before-download` | Same |  |
| `--no-exec-before-download` | Same |  |
| `--convert-subs`, `--convert-sub`, `--convert-subtitles` | Same |  |
| `--convert-thumbnails` | Same |  |
| `--split-chapters`, `--split-tracks` | Same |  |
| `--no-split-chapters`, `--no-split-tracks` | Same |  |
| `--remove-chapters` | Same |  |
| `--no-remove-chapters` | Same |  |
| `--force-keyframes-at-cuts` | Same |  |
| `--no-force-keyframes-at-cuts` | Same |  |
| `--use-postprocessor` | Same |  |

## SponsorBlock Options

| Option | mmrl | Notes |
| --- | --- | --- |
| `--sponsorblock-mark` | Same |  |
| `--sponsorblock-remove` | Same |  |
| `--sponsorblock-chapter-title` | Same |  |
| `--no-sponsorblock` | Same |  |
| `--sponsorblock-api` | Same |  |

## Extractor Options

| Option | mmrl | Notes |
| --- | --- | --- |
| `--extractor-retries` | Not yet | Read and checked (milestone 9). |
| `--allow-dynamic-mpd`, `--no-ignore-dynamic-mpd` | Not yet | Read and checked (7d). |
| `--ignore-dynamic-mpd`, `--no-allow-dynamic-mpd` | Not yet | Read and checked (7d). |
| `--hls-split-discontinuity` | Not yet | Read and checked (7d). |
| `--no-hls-split-discontinuity` | Not yet | Read and checked (7d). |
| `--extractor-args` | Not yet | Read and checked; adapters do not read them yet (milestone 9). |
