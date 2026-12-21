# Options

Every option of yt-dlp 2026.12.12 and what `mmrl` does with it. `mmrl` takes them all, under the
same names, with the same defaults, checks and error messages, and reads `mmrl.conf` files where yt-dlp reads
`yt-dlp.conf`.

- **Same**: works as in yt-dlp, checked against yt-dlp by the command line tests.
- **Differs**: works, with the difference given.
- **Not yet**: read and checked, but nothing is done with it yet. The milestone in the note brings it.
- **Not planned**: see the note.

Of 292 options: 229 same, 35 differ, 18 not yet, 10 not planned.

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
| `--wait-for-video` | Differs | Waits for a video that has no formats yet, then looks again, as yt-dlp. Adapters cannot yet say that a channel is not live now, which yt-dlp also waits for. |
| `--no-wait-for-video` | Differs | Waits for a video that has no formats yet, then looks again, as yt-dlp. Adapters cannot yet say that a channel is not live now, which yt-dlp also waits for. |
| `--mark-watched` | Not yet | Read and checked (milestone 9). |
| `--no-mark-watched` | Not yet | Read and checked (milestone 9). |
| `--no-colors`, `--no-colours` | Same |  |
| `--color` | Same |  |
| `--compat-options` | Differs | Every name is accepted; the ones that change what mmrl does are listed in the roadmap. |
| `--alias` | Same |  |
| `-t`, `--preset-alias` | Same |  |

## Network Options

| Option | mmrl | Notes |
| --- | --- | --- |
| `--proxy` | Same |  |
| `--socket-timeout` | Same |  |
| `--source-address` | Differs | As yt-dlp with the libcurl transport, and passed to curl, wget and aria2c. The Windows (WinHTTP) build cannot choose the address and stops with an error. |
| `--impersonate` | Not planned | Read and checked; mmrl does not imitate a browser's TLS (see the roadmap). |
| `--list-impersonate-targets` | Not planned | Lists no targets: mmrl does not imitate a browser's TLS. |
| `-4`, `--force-ipv4` | Differs | As yt-dlp with the libcurl transport, and passed to curl, wget and aria2c. The Windows (WinHTTP) build cannot choose the address and stops with an error. |
| `-6`, `--force-ipv6` | Differs | As yt-dlp with the libcurl transport, and passed to curl, wget and aria2c. The Windows (WinHTTP) build cannot choose the address and stops with an error. |
| `--enable-file-urls` | Differs | Reads file: URLs as yt-dlp, with the same headers and errors; the message when it is off names mmrl. Only an empty host, localhost and 127.0.0.1 count as this computer, not its own host name. data: URLs are always read, as yt-dlp. |

## Geo-restriction

| Option | mmrl | Notes |
| --- | --- | --- |
| `--geo-verification-proxy` | Not yet | Read and checked; only site adapters use it (milestone 9). |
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
| `-N`, `--concurrent-fragments` | Same |  |
| `-r`, `--limit-rate`, `--rate-limit` | Same |  |
| `--throttled-rate` | Same |  |
| `-R`, `--retries` | Same |  |
| `--file-access-retries` | Same |  |
| `--fragment-retries` | Same |  |
| `--retry-sleep` | Same |  |
| `--skip-unavailable-fragments`, `--no-abort-on-unavailable-fragments` | Same |  |
| `--abort-on-unavailable-fragments`, `--no-skip-unavailable-fragments` | Same |  |
| `--keep-fragments` | Same |  |
| `--no-keep-fragments` | Same |  |
| `--buffer-size` | Differs | Read and checked; mmrl reads in blocks of its own size, which changes nothing you can see. |
| `--resize-buffer` | Differs | Read and checked; mmrl reads in blocks of its own size, which changes nothing you can see. |
| `--no-resize-buffer` | Differs | Read and checked; mmrl reads in blocks of its own size, which changes nothing you can see. |
| `--http-chunk-size` | Same |  |
| `--test` | Same |  |
| `--playlist-reverse` | Same |  |
| `--no-playlist-reverse` | Same |  |
| `--playlist-random` | Same |  |
| `--lazy-playlist` | Same |  |
| `--no-lazy-playlist` | Same |  |
| `--hls-prefer-native` | Same |  |
| `--hls-prefer-ffmpeg` | Same |  |
| `--hls-use-mpegts` | Same |  |
| `--no-hls-use-mpegts` | Same |  |
| `--download-sections` | Differs | Cut with ffmpeg as yt-dlp; ffmpeg's messages show only with -v, Smooth Streaming and one part of an HLS playlist can't be cut, and ffmpeg gets no proxy. |
| `--downloader`, `--external-downloader` | Differs | As yt-dlp; their messages show only with -v. |
| `--downloader-args`, `--external-downloader-args` | Same |  |

## Filesystem Options

| Option | mmrl | Notes |
| --- | --- | --- |
| `-a`, `--batch-file` | Same |  |
| `--no-batch-file` | Same |  |
| `--id` | Same |  |
| `-P`, `--paths` | Same |  |
| `-o`, `--output` | Same |  |
| `--output-na-placeholder` | Same |  |
| `--autonumber-size` | Same |  |
| `--autonumber-start` | Same |  |
| `--restrict-filenames` | Same |  |
| `--no-restrict-filenames` | Same |  |
| `--windows-filenames` | Same |  |
| `--no-windows-filenames` | Same |  |
| `--trim-filenames`, `--trim-file-names` | Same |  |
| `-w`, `--no-overwrites` | Same |  |
| `--force-overwrites`, `--yes-overwrites` | Same |  |
| `--no-force-overwrites` | Same |  |
| `-c`, `--continue` | Same |  |
| `--no-continue` | Same |  |
| `--part` | Same |  |
| `--no-part` | Same |  |
| `--mtime` | Same |  |
| `--no-mtime` | Same |  |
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
| `--cookies` | Differs | As yt-dlp, but the saved file says it was generated by MMRL. |
| `--no-cookies` | Differs | As yt-dlp, but the saved file says it was generated by MMRL. |
| `--cookies-from-browser` | Differs | Reads every browser yt-dlp reads; the GNOME keyring is read with secret-tool instead of the secretstorage module, and profile folders are searched in name order. |
| `--no-cookies-from-browser` | Differs | Reads every browser yt-dlp reads; the GNOME keyring is read with secret-tool instead of the secretstorage module, and profile folders are searched in name order. |
| `--cache-dir` | Differs | As yt-dlp; the default folder is ~/.cache/mmrl (under $XDG_CACHE_HOME when set), and files are marked with mmrl's version. |
| `--no-cache-dir` | Differs | As yt-dlp; the default folder is ~/.cache/mmrl (under $XDG_CACHE_HOME when set), and files are marked with mmrl's version. |
| `--rm-cache-dir` | Differs | As yt-dlp; a folder that does not look like a cache folder is refused with one line, not a traceback. |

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
| `--console-title` | Same |  |
| `--progress-template` | Same |  |
| `--progress-delta` | Same |  |
| `-v`, `--verbose` | Same |  |
| `--dump-pages` | Not yet | Read and checked (milestone 9). |
| `--write-pages` | Not yet | Read and checked (milestone 9). |
| `--load-pages` | Not yet | Read and checked (milestone 9). |
| `--print-traffic` | Differs | Prints each request and response in http.client's format, as yt-dlp; yt-dlp's own request-handler lines are left out, on Windows only the last request of a redirect chain is shown, and a host's own fetch callback prints nothing. |

## Workarounds

| Option | mmrl | Notes |
| --- | --- | --- |
| `--encoding` | Differs | UTF-8, ASCII, Latin-1 and Windows-1252, with their usual aliases; any other encoding is written as UTF-8. |
| `--legacy-server-connect` | Not yet | Read and checked. libcurl and WinHTTP have no portable switch for OpenSSL's legacy renegotiation, so servers that need it still fail (milestone 9). |
| `--no-check-certificates` | Same | Also passed to curl, wget and aria2c. |
| `--prefer-insecure`, `--prefer-unsecure` | Not yet | Read and checked (milestone 9, with the adapters that offer it). |
| `--user-agent` | Same |  |
| `--referer` | Same |  |
| `--add-headers` | Same |  |
| `--bidi-workaround` | Same |  |
| `--sleep-requests` | Not yet | Read and checked; requests are not spaced out yet (milestone 9, with the adapters' request messages). |
| `--sleep-interval`, `--min-sleep-interval` | Same |  |
| `--max-sleep-interval` | Same |  |
| `--sleep-subtitles` | Same |  |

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
| `--check-formats` | Same |  |
| `--check-all-formats` | Same |  |
| `--no-check-formats` | Same |  |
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
| `-u`, `--username` | Same |  |
| `-p`, `--password` | Same |  |
| `-2`, `--twofactor` | Same |  |
| `-n`, `--netrc` | Differs | As yt-dlp, but a .netrc that is not UTF-8 is not read in the locale's encoding, and "~user" is not expanded. |
| `--netrc-location` | Differs | As yt-dlp, but "~user" is not expanded. |
| `--netrc-cmd` | Same |  |
| `--video-password` | Same |  |
| `--ap-mso` | Not yet | Refused for now: TV provider sign-in (milestone 8). |
| `--ap-username` | Not yet | Read and checked (milestone 8). |
| `--ap-password` | Not yet | Read and checked (milestone 8). |
| `--ap-list-mso` | Not yet | Lists no providers yet (milestone 8). |
| `--client-certificate` | Differs | A PEM file, as yt-dlp. On Windows the certificate must be installed with its key in your Personal store, or be a PKCS#12 (.pfx) file. |
| `--client-certificate-key` | Differs | As yt-dlp; on Windows a separate key file cannot be used. |
| `--client-certificate-password` | Same | On Windows it opens a PKCS#12 file. |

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
| `--extractor-retries` | Same | Used by the adapters that retry a request the site refused for now, SoundCloud so far. |
| `--allow-dynamic-mpd`, `--no-ignore-dynamic-mpd` | Same |  |
| `--ignore-dynamic-mpd`, `--no-allow-dynamic-mpd` | Same |  |
| `--hls-split-discontinuity` | Same |  |
| `--no-hls-split-discontinuity` | Same |  |
| `--extractor-args` | Differs | Passed to adapters, which read the arguments of their own sites (SoundCloud's `formats` and Vimeo's `client` so far). Arguments for sites mmrl has no adapter for yet do nothing. |
