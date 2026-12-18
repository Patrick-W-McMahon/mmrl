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
    'color': (NOT_YET, 'Read and checked; output has no colors yet (7d).'),
    'compat_opts': (DIFFERS, 'Every name is accepted; the ones that change what mmrl does are listed in the roadmap.'),
    'remote_components': (NOT_PLANNED, 'Needs a JavaScript runtime, which needs a decision first (milestone 9).'),
    'js_runtimes': (NOT_PLANNED, 'Needs a JavaScript runtime, which needs a decision first (milestone 9).'),
    # Network
    'source_address': (NOT_YET, 'Read and checked; requests do not bind an address yet (milestone 8).'),
    'impersonate': (NOT_PLANNED, 'Read and checked; mmrl does not imitate a browser\'s TLS (see the roadmap).'),
    'list_impersonate_targets': (NOT_PLANNED, 'Lists no targets: mmrl does not imitate a browser\'s TLS.'),
    'legacy_server_connect': (NOT_YET, 'Read and checked (milestone 8).'),
    'no_check_certificate': (NOT_YET, 'Read and checked; certificates are always checked for now (milestone 8).'),
    'prefer_insecure': (NOT_YET, 'Read and checked (milestone 9, with the adapters that offer it).'),
    'enable_file_urls': (NOT_YET, 'Read and checked; file:// URLs are not opened yet (milestone 8).'),
    'client_certificate': (NOT_YET, 'Read and checked (milestone 8).'),
    'client_certificate_key': (NOT_YET, 'Read and checked (milestone 8).'),
    'client_certificate_password': (NOT_YET, 'Read and checked (milestone 8).'),
    # Geo-restriction
    'geo_verification_proxy': (NOT_YET, 'Read and checked (milestone 8).'),
    '--xff': (DIFFERS, 'Only "default" and "never": mmrl does not forge location headers.'),
    '--geo-bypass': (DIFFERS, 'Same as `--xff default`: mmrl does not forge location headers.'),
    '--no-geo-bypass': (SAME, 'mmrl never forges location headers, so this changes nothing.'),
    '--geo-bypass-country': (NOT_PLANNED, 'Refused: mmrl does not forge location headers.'),
    '--geo-bypass-ip-block': (NOT_PLANNED, 'Refused: mmrl does not forge location headers.'),
    # Video selection
    'noplaylist': (NOT_YET, 'Read and checked; adapters are not told yet (milestone 9).'),
    # Download
    'concurrent_fragment_downloads': (NOT_YET, 'Read and checked; fragments are downloaded one at a time (7d).'),
    'throttledratelimit': (NOT_YET, 'Read and checked (7d).'),
    'file_access_retries': (NOT_YET, 'Read and checked (7d).'),
    'retry_sleep': (NOT_YET, 'Read and checked; retries do not sleep yet (7d).'),
    'skip_unavailable_fragments': (SAME, ''),
    'keep_fragments': (NOT_YET, 'Read and checked; fragments are always deleted (7d).'),
    'buffersize': (NOT_YET, 'Read and checked (7d).'),
    'noresizebuffer': (NOT_YET, 'Read and checked (7d).'),
    'test': (NOT_YET, 'Read and checked (7d).'),
    'hls_split_discontinuity': (NOT_YET, 'Read and checked (7d).'),
    'dynamic_mpd': (NOT_YET, 'Read and checked (7d).'),
    'hls_use_mpegts': (NOT_YET, 'Read and checked (7d).'),
    'download_ranges': (NOT_YET, 'Read and checked; whole files are downloaded (7d).'),
    'hls_prefer_native': (NOT_YET, 'Read and checked; mmrl always downloads HLS itself (7d).'),
    'external_downloader': (NOT_YET, 'Read and checked; mmrl always downloads itself (7d).'),
    'external_downloader_args': (NOT_YET, 'Read and checked (7d).'),
    # Filesystem
    'trim_file_name': (NOT_YET, 'Read and checked; names are not shortened yet (7d).'),
    'updatetime': (NOT_YET, 'Read and checked; files keep the time they were written (7d).'),
    'cachedir': (NOT_YET, 'Read and checked; mmrl keeps no cache yet (milestone 9).'),
    'rm_cachedir': (NOT_YET, 'Accepted; mmrl keeps no cache yet (milestone 9).'),
    # Verbosity and simulation
    'dump_intermediate_pages': (NOT_YET, 'Read and checked (milestone 9).'),
    'write_pages': (NOT_YET, 'Read and checked (milestone 9).'),
    'load_pages': (NOT_YET, 'Read and checked (milestone 9).'),
    'debug_printtraffic': (NOT_YET, 'Read and checked (7d).'),
    'consoletitle': (NOT_YET, 'Read and checked (7d).'),
    # Workarounds
    'encoding': (NOT_YET, 'Read and checked; output is always UTF-8 (7d).'),
    'bidi_workaround': (NOT_YET, 'Read and checked (7d).'),
    'sleep_interval_requests': (NOT_YET, 'Read and checked; requests are not spaced out yet (7d).'),
    'sleep_interval_subtitles': (NOT_YET, 'Read and checked (7d).'),
    # Video format
    'check_formats': (NOT_YET, 'Read and checked; formats are not tested before choosing (7d).'),
    'allow_unplayable_formats': (NOT_PLANNED, 'Refused in spirit: these are DRM formats, which mmrl does not handle.'),
    # Subtitles: all the same.
    # Authentication
    'username': (NOT_YET, 'Read and checked (milestone 8).'),
    'password': (NOT_YET, 'Read and checked (milestone 8).'),
    'twofactor': (NOT_YET, 'Read and checked (milestone 8).'),
    'usenetrc': (NOT_YET, 'Read and checked (milestone 8).'),
    'netrc_location': (NOT_YET, 'Read and checked (milestone 8).'),
    'netrc_cmd': (NOT_YET, 'Read and checked (milestone 8).'),
    'videopassword': (NOT_YET, 'Read and checked (milestone 8).'),
    'ap_mso': (NOT_YET, 'Refused for now: TV provider sign-in (milestone 8).'),
    'ap_username': (NOT_YET, 'Read and checked (milestone 8).'),
    'ap_password': (NOT_YET, 'Read and checked (milestone 8).'),
    'ap_list_mso': (NOT_YET, 'Lists no providers yet (milestone 8).'),
    'cookiefile': (NOT_YET, 'Read and checked (milestone 8).'),
    'cookiesfrombrowser': (NOT_YET, 'Read and checked (milestone 8).'),
    # Post-processing
    'exec_cmd': (DIFFERS, 'Same commands and stages. post_process runs after mmrl has moved the file, and before_dl runs '
                          'before the files beside the video are written; yt-dlp does both the other way round.'),
    # Extractor
    'extractor_retries': (NOT_YET, 'Read and checked (milestone 9).'),
    'extractor_args': (NOT_YET, 'Read and checked; adapters do not read them yet (milestone 9).'),
    'mark_watched': (NOT_YET, 'Read and checked (milestone 9).'),
    'wait_for_video': (NOT_YET, 'Read and checked (7d).'),
    'useid': (NOT_YET, 'Read and checked (7d).'),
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
