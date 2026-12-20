"""Writes docs/options.md: every yt-dlp option and what mmrl does with it.

The list of options comes from yt-dlp's own parser, so no option is left out.
What mmrl does with each one is kept by hand in STATUS below; an option that
is not listed there works as it does in yt-dlp, checked by the command line
tests (tests/cli_options_test.cpp and tests/cli_run_test.cpp).

Run with a Python that has yt-dlp installed:
    python -I tests/tools/gen_options_doc.py > docs/options.md
"""
import yt_dlp
from yt_dlp.options import create_parser

SAME = 'Same'
DIFFERS = 'Differs'
NOT_YET = 'Not yet'
NOT_PLANNED = 'Not planned'

# Keyed by an option's long name, or by its dest for every option that sets it.
STATUS = {
    # General
    'update_self': (DIFFERS, 'Accepted; mmrl does not update itself. Update it the way you installed it (milestone 9).'),
    'default_search': (NOT_YET, 'Read and checked; plain words are not searched yet (milestone 9).'),
    'force_generic_extractor': (NOT_YET, 'Read and checked; the matching adapter is always used (milestone 9).'),
    'allowed_extractors': (NOT_YET, 'Read and checked; every adapter is used for now (milestone 9).'),
    'list_extractors': (DIFFERS, 'Lists the Lua adapters mmrl found.'),
    'list_extractor_descriptions': (DIFFERS, 'Lists the Lua adapters mmrl found.'),
    'compat_opts': (DIFFERS, 'Every name is accepted; the ones that change what mmrl does are listed in the roadmap.'),
    'remote_components': (NOT_PLANNED, 'Needs a JavaScript runtime, which needs a decision first (milestone 9).'),
    'js_runtimes': (NOT_PLANNED, 'Needs a JavaScript runtime, which needs a decision first (milestone 9).'),
    # Network
    'source_address': (DIFFERS, 'As yt-dlp with the libcurl transport, and passed to curl, wget and aria2c. The Windows (WinHTTP) build cannot choose the address and stops with an error.'),
    'impersonate': (NOT_PLANNED, 'Read and checked; mmrl does not imitate a browser\'s TLS (see the roadmap).'),
    'list_impersonate_targets': (NOT_PLANNED, 'Lists no targets: mmrl does not imitate a browser\'s TLS.'),
    'legacy_server_connect': (NOT_YET, 'Read and checked. libcurl and WinHTTP have no portable switch for OpenSSL\'s legacy renegotiation, so servers that need it still fail (milestone 9).'),
    'no_check_certificate': (SAME, 'Also passed to curl, wget and aria2c.'),
    'prefer_insecure': (NOT_YET, 'Read and checked (milestone 9, with the adapters that offer it).'),
    'enable_file_urls': (DIFFERS, 'Reads file: URLs as yt-dlp, with the same headers and errors; the message when it is off names mmrl. Only an empty host, localhost and 127.0.0.1 count as this computer, not its own host name. data: URLs are always read, as yt-dlp.'),
    'client_certificate': (DIFFERS, 'A PEM file, as yt-dlp. On Windows the certificate must be installed with its key in your Personal store, or be a PKCS#12 (.pfx) file.'),
    'client_certificate_key': (DIFFERS, 'As yt-dlp; on Windows a separate key file cannot be used.'),
    'client_certificate_password': (SAME, 'On Windows it opens a PKCS#12 file.'),
    # Geo-restriction
    'geo_verification_proxy': (NOT_YET, 'Read and checked; only site adapters use it (milestone 9).'),
    '--xff': (DIFFERS, 'Only "default" and "never": mmrl does not forge location headers.'),
    '--geo-bypass': (DIFFERS, 'Same as `--xff default`: mmrl does not forge location headers.'),
    '--no-geo-bypass': (SAME, 'mmrl never forges location headers, so this changes nothing.'),
    '--geo-bypass-country': (NOT_PLANNED, 'Refused: mmrl does not forge location headers.'),
    '--geo-bypass-ip-block': (NOT_PLANNED, 'Refused: mmrl does not forge location headers.'),
    # Video selection
    'noplaylist': (NOT_YET, 'Read and checked; adapters are not told yet (milestone 9).'),
    # Download
    'retry_sleep': (SAME, ''),
    'skip_unavailable_fragments': (SAME, ''),
    'buffersize': (DIFFERS, 'Read and checked; mmrl reads in blocks of its own size, which changes nothing you can see.'),
    'noresizebuffer': (DIFFERS, 'Read and checked; mmrl reads in blocks of its own size, which changes nothing you can see.'),
    'download_ranges': (DIFFERS, "Cut with ffmpeg as yt-dlp; ffmpeg's messages show only with -v, Smooth Streaming and one part of an HLS playlist can't be cut, and ffmpeg gets no proxy."),
    'hls_prefer_native': (SAME, ''),
    'external_downloader': (DIFFERS, "As yt-dlp; their messages show only with -v."),
    'external_downloader_args': (SAME, ''),
    # Filesystem
    'cachedir': (DIFFERS, "As yt-dlp; the default folder is ~/.cache/mmrl (under $XDG_CACHE_HOME when set), and files are marked with mmrl's version."),
    'rm_cachedir': (DIFFERS, 'As yt-dlp; a folder that does not look like a cache folder is refused with one line, not a traceback.'),
    # Verbosity and simulation
    'dump_intermediate_pages': (NOT_YET, 'Read and checked (milestone 9).'),
    'write_pages': (NOT_YET, 'Read and checked (milestone 9).'),
    'load_pages': (NOT_YET, 'Read and checked (milestone 9).'),
    'debug_printtraffic': (DIFFERS, "Prints each request and response in http.client's format, as yt-dlp; yt-dlp's own request-handler lines are left out, on Windows only the last request of a redirect chain is shown, and a host's own fetch callback prints nothing."),
    # Workarounds
    'encoding': (DIFFERS, 'UTF-8, ASCII, Latin-1 and Windows-1252, with their usual aliases; any other encoding is written as UTF-8.'),
    'sleep_interval_requests': (NOT_YET, "Read and checked; requests are not spaced out yet (milestone 9, with the adapters' request messages)."),
    # Video format
    'allow_unplayable_formats': (NOT_PLANNED, 'Refused in spirit: these are DRM formats, which mmrl does not handle.'),
    # Subtitles: all the same.
    # Authentication
    'usenetrc': (DIFFERS, 'As yt-dlp, but a .netrc that is not UTF-8 is not read in the locale\'s encoding, and "~user" is not expanded.'),
    'netrc_location': (DIFFERS, 'As yt-dlp, but "~user" is not expanded.'),
    'ap_mso': (NOT_YET, 'Refused for now: TV provider sign-in (milestone 8).'),
    'ap_username': (NOT_YET, 'Read and checked (milestone 8).'),
    'ap_password': (NOT_YET, 'Read and checked (milestone 8).'),
    'ap_list_mso': (NOT_YET, 'Lists no providers yet (milestone 8).'),
    'cookiefile': (DIFFERS, 'As yt-dlp, but the saved file says it was generated by MMRL.'),
    'cookiesfrombrowser': (DIFFERS, 'Reads every browser yt-dlp reads; the GNOME keyring is read with secret-tool instead of the secretstorage module, and profile folders are searched in name order.'),
    # Post-processing
    'exec_cmd': (DIFFERS, 'Same commands and stages. post_process runs after mmrl has moved the file, and before_dl runs '
                          'before the files beside the video are written; yt-dlp does both the other way round.'),
    # Extractor
    'extractor_retries': (SAME, 'Used by the adapters that retry a request the site refused for now, SoundCloud so far.'),
    'extractor_args': (DIFFERS, 'Passed to adapters, which read the arguments of their own sites (SoundCloud\'s `formats` so far). Arguments for sites mmrl has no adapter for yet do nothing.'),
    'mark_watched': (NOT_YET, 'Read and checked (milestone 9).'),
    'wait_for_video': (DIFFERS, 'Waits for a video that has no formats yet, then looks again, as yt-dlp. Adapters cannot yet say that a channel is not live now, which yt-dlp also waits for.'),
}


def names(opt):
    return ', '.join(f'`{s}`' for s in opt._short_opts + opt._long_opts)


def main():
    parser = create_parser()
    counts = {SAME: 0, DIFFERS: 0, NOT_YET: 0, NOT_PLANNED: 0}
    rows_by_group = []
    seen = set()
    for group in parser.option_groups:
        rows = []
        for opt in group.option_list:
            key = next((o for o in opt._long_opts if o in STATUS), opt.dest)
            status, note = STATUS.get(key, (SAME, ''))
            counts[status] += 1
            seen.add(key)
            rows.append(f'| {names(opt)} | {status} | {note} |')
        rows_by_group.append((group.title, rows))
    unknown = sorted(d for d in STATUS if d not in seen)
    if unknown:
        raise SystemExit(f'STATUS names options yt-dlp does not have: {unknown}')

    out = [
        '# Options',
        '',
        f'Every option of yt-dlp {yt_dlp.version.__version__} and what `mmrl` does with it. `mmrl` takes them all, under the',
        'same names, with the same defaults, checks and error messages, and reads `mmrl.conf` files where yt-dlp reads',
        '`yt-dlp.conf`.',
        '',
        '- **Same**: works as in yt-dlp, checked against yt-dlp by the command line tests.',
        '- **Differs**: works, with the difference given.',
        '- **Not yet**: read and checked, but nothing is done with it yet. The milestone in the note brings it.',
        '- **Not planned**: see the note.',
        '',
        f'Of {sum(counts.values())} options: {counts[SAME]} same, {counts[DIFFERS]} differ, {counts[NOT_YET]} not yet, '
        f'{counts[NOT_PLANNED]} not planned.',
        '',
        'This page is written by `tests/tools/gen_options_doc.py`; change the table there.',
    ]
    for title, rows in rows_by_group:
        out += ['', f'## {title}', '', '| Option | mmrl | Notes |', '| --- | --- | --- |', *rows]
    print('\n'.join(out))


if __name__ == '__main__':
    main()
