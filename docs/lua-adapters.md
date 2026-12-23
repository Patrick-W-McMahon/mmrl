# Lua adapter guide

An adapter teaches MMRL how to find media on one site. It is a Lua 5.4 file in the adapter directory that the host passes to `mmrl_create`. The format may still change before 1.0.

```text
my-app/
  adapters/
    example-video.lua
    another-site.lua
```

MMRL loads every `*.lua` file directly inside that directory, in file name order. The directory can be anywhere the app can read; it does not have to sit beside the library. Only load adapters your application trusts.

## An adapter file

The file returns a table with `name`, `hosts` and `extract`, and optionally `key`, `urls`, `schemes`, `variants`, `initialize`, `search_prefix`, `search`, `page` and `comments`. `key` is yt-dlp's `ie_key`, the `extractor_key` in results, such as `"VimeoAlbum"` for an adapter named `"vimeo:album"`: letters, digits and `_`. Without it, the key is the name with its first letter capitalized.

```lua
return {
  -- Unique within the directory: letters, digits, "-", "_", "." and ":".
  -- It is the "extractor" in results and starts the adapter's messages, as
  -- yt-dlp's IE_NAME does.
  name = "example-video",

  -- Lowercase host names. "*.example.com" matches every subdomain of
  -- example.com, but not example.com itself.
  -- At most 4096 hosts (PeerTube lists about 1,300 instances) and 256 urls.
  hosts = { "video.example.com", "*.video.example.com" },

  -- Optional: yt-dlp's _VALID_URL, as Python patterns. With them, the adapter
  -- takes a URL on its hosts only when one matches from the start, so two
  -- adapters can share a host. Without them, it takes every URL on its hosts.
  urls = { [[https?://video\.example\.com/watch/(?P<id>\d+)]] },

  -- Optional: app link schemes the adapter takes, such as "instagram" for
  -- instagram://media?id=1 (any lowercase scheme but http, https, file and
  -- data). Such a link reaches only the adapter that lists its scheme, and
  -- then only when one of its urls matches. An adapter that takes only app
  -- links can leave out hosts.
  -- schemes = { "example" },

  -- Called with the page URL. Return a result table, or nil for "no media here".
  extract = function(url)
    local page = mmrl.fetch(url)
    if page.status ~= 200 then
      return nil
    end

    local src = page.body:match('<source src="([^"]+)"')
    if not src then
      return nil
    end

    return {
      title = page.body:match("<title>([^<]*)</title>"),
      media = {
        { kind = "video", url = mmrl.resolve_url(page.url, src), ext = "mp4" },
      },
    }
  end,
}
```

When several adapters list the same host, the first file in name order wins. A URL whose host no adapter lists goes to [generic discovery](#generic-discovery).

One file can make more than one adapter, as yt-dlp's extractors that subclass another do. Its table lists the other names in `variants`, up to 32. MMRL then runs the file again for each, in a Lua state of its own, with the variant's name as the file's argument (`...`), and the file returns that variant's table, with that `name`. The variants come right after the file's first adapter, in the order listed. `adapters/vimeo.lua` makes `vimeo:ondemand` this way:

```lua
local VARIANT = ...            -- nil for the first adapter, "vimeo:ondemand" for the variant
local NAME = VARIANT or "vimeo"
-- ...
return {
  name = NAME,
  key = VARIANT and "VimeoOndemand" or "Vimeo",
  variants = (not VARIANT) and { "vimeo:ondemand" } or nil,
  -- ...
}
```

## Results

An adapter function returns `nil` for "nothing here", or a table whose `type` says what it found. The fields follow yt-dlp's info dictionary, so MMRL's JSON reads like yt-dlp's.

| `type` | Meaning | Required fields |
| --- | --- | --- |
| `"video"` (the default) | One item with media candidates. Audio-only items are videos too, as in yt-dlp. | `media`, a non-empty list; an empty one only for a video with no media yet, such as a live stream that hasn't started (`live_status = "is_upcoming"`), which a host keeps only with `keep_videos_without_media`. A video inside a playlist's `entries` may have an empty `media` list, as yt-dlp's may; a host gets "No video formats found!" when it selects formats for it |
| `"playlist"` | A list of entries: a playlist, a channel, search results. | `entries`, a list of videos and `"url"` entries; `mmrl.null` in it is an entry the site lists with nothing in it (yt-dlp's `None`), which keeps its place in the numbering and is `null` in the JSON |
| `"url"` | "The media is over there": an embedded player, a short link, a playlist item. | `url`: an http(s), `file:` or `data:` URL, or an app link whose scheme an adapter lists, such as `"wistia:<id>"` |

At the top level, MMRL follows a `"url"` result: it discovers that page with the adapter that handles it (or generic discovery), up to three pages deep, and refuses a URL that points back to a page already visited. Inside a playlist, `"url"` entries stay as they are and the host discovers the ones it wants (`mmrl_discover_entry`); an entry with `transparent = true` then keeps its own fields over the video's, its `id` too unless it sets `section_start` or `section_end`, while the video keeps its own `webpage_url`, as yt-dlp's `url_transparent` entries do. As in yt-dlp, such an entry keeps only the fields the adapter set: MMRL derives no dates or `duration_string` for it until its page is discovered. A top-level `"url"` result with `transparent = true` is yt-dlp's `url_transparent`: the page it points to is discovered as usual, then the fields this result sets go over that page's, except `id` (kept unless the result sets `section_start` or `section_end`), and `webpage_url` stays this page's. A post on a forum that links to a video elsewhere uses it to keep its own title and counts. An entry's `ie_key` in the JSON is the adapter that would handle its URL; a `"url"` result may name one with `ie = "Bandcamp"` (an adapter's name, or its key as yt-dlp's `ie_key`), or set `ie = false` for none, as yt-dlp's `url_result` without an extractor. A video, or a video in a playlist's `entries`, may name the adapter it belongs to with `ie` too; its `extractor` and `extractor_key` are then that adapter's, as a Pinterest board's pins are Pinterest videos.

An adapter's playlist with no entries is a result, as in yt-dlp; only generic discovery's empty playlist counts as finding no media.

MMRL rejects a field it does not know, and any value that breaks the rules below, with `MMRL_ERR_INVALID_RESULT` and a message naming the field, such as `media[2].vcodec must be a codec name`.

### Metadata

Any result or entry may carry these fields. Text is valid UTF-8 on one line unless the table says otherwise.

| Field | Type |
| --- | --- |
| `id`, `display_id` | Text, at most 256 bytes. When `id` is missing, MMRL uses the last part of the page URL without its extension, as yt-dlp does. A playlist's `id` may be `mmrl.null`: it then has none, as yt-dlp's `playlist_result` with no id. |
| `title`, `alt_title` | Text, at most 4096 bytes |
| `description` | Text with line breaks, at most 64 KiB |
| `uploader`, `uploader_id`, `channel`, `channel_id`, `creator`, `location`, `license`, `series`, `series_id`, `season`, `episode`, `episode_id`, `season_id`, `track`, `track_id`, `artist`, `album`, `album_artist`, `album_type`, `composer`, `genre` | Text, at most 1024 bytes |
| `uploader_url`, `channel_url`, `thumbnail`, `webpage_url` | Absolute http(s) URL, kept as written. MMRL sets `webpage_url` to the page URL when the adapter leaves it out, and keeps the adapter's own one, as yt-dlp does. A `thumbnail` of `""` is kept as it is and adds no thumbnail. An `uploader_url` or `channel_url` of `""` is kept too, as yt-dlp's `format_field` gives it for a post with no uploader. A `thumbnail` (and a thumbnail's or a format's `url`) goes through yt-dlp's `sanitize_url` first, so `//host/...` takes `http:`. A video may set `webpage_url = mmrl.null`, as a yt-dlp extractor that gives `None`: it stays `null`, with no `webpage_url_basename` or `webpage_url_domain`. A video may also set `webpage_url = ""`, which stays `""`, with no page fields either. |
| `language` | Language tag such as `"en"` or `"pt-BR"` |
| `timestamp`, `release_timestamp`, `modified_timestamp` | Seconds since 1970-01-01 UTC, whole or not, as the site gives them. MMRL fills in `upload_date`, `release_date` and `modified_date` from them. |
| `upload_date`, `release_date`, `modified_date` | `"YYYYMMDD"` |
| `duration` | Seconds, a number. MMRL adds `duration_string`. |
| `section_start`, `section_end` | Seconds, a number: the part of the media this video is, such as a clip of a longer stream. MMRL downloads that part with ffmpeg, as yt-dlp does. |
| `start_time`, `end_time` | Seconds, a number: where the page says to start or stop playing, such as a link's `?t=5m10s`. Shown in JSON only, as in yt-dlp. |
| `view_count`, `concurrent_view_count`, `like_count`, `dislike_count`, `repost_count`, `comment_count`, `channel_follower_count`, `episode_number` | Whole number |
| `release_year`, `season_number`, `track_number`, `disc_number` | Whole number up to 10000 |
| `age_limit` | Whole number, 0 to 120 |
| `average_rating` | Number, 0 to 100 |
| `live_status` | `"not_live"`, `"is_live"`, `"is_upcoming"`, `"was_live"` or `"post_live"`. MMRL adds `is_live` and `was_live`. |
| `channel_is_verified` | `true` or `false` |
| `is_live`, `was_live` | `true` or `false`, as yt-dlp's fields. Without `live_status`, MMRL works it out from them as yt-dlp does: `is_live` or `was_live` when one is true, `not_live` when both are false. |
| `availability` | `"private"`, `"premium_only"`, `"subscriber_only"`, `"needs_auth"`, `"unlisted"` or `"public"` |
| `tags`, `categories`, `cast` | List of text |
| `artists`, `album_artists`, `composers`, `creators`, `genres` | List of text. As yt-dlp does, MMRL fills each from its one-value field (`artist = "A, B"` gives `artists = {"A", "B"}`) and the other way round, when only one is given. |
| `thumbnails` | List of `{ url, id, ext, width, height, filesize, preference, http_headers }`; only `url` is required. An `id` is one line of text; when it goes into a file name, its slashes become `_`. `http_headers` are the headers a request for the picture needs, as for a format. MMRL sets `thumbnail` to the best one when it is missing. A thumbnail built with `mmrl.ordered()` keeps its fields in that order in JSON; others come out sorted. |
| `chapters` | List of `{ start_time, end_time, title }` in order; only `start_time` is required. Whole-number times stay integers. A chapter built with `mmrl.ordered()` keeps its fields in that order in JSON; others come out as start_time, end_time, title. |
| `subtitles`, `automatic_captions` | Language tag to a list of `{ url, ext, name }`; only `url` is required. Languages come out in the table's order as `mmrl.keys` gives it, so build the table with `mmrl.ordered()` to keep the site's order. |
| `comments` | List of comments, as below. Most adapters leave this to the `comments` function instead. |
| `_old_archive_ids` | yt-dlp's `_old_archive_ids`: a list of earlier download archive entries for this video, each `"<extractor key in lowercase> <id>"`, such as `"twitchclips 123"`. A video in the archive under one of them counts as downloaded. |
| `_format_sort_fields` | yt-dlp's `_format_sort_fields`: a list of `-S` items, such as `{ "source" }`, that sort this video's formats after the user's `-S` and before the default order. Numbered format ids follow it too. |
| `extractor_key` | A video in a playlist's `entries` may give its own `extractor_key` (letters, digits and `_`), as a yt-dlp extractor that sets it on the videos of a list while their `extractor` stays the list's: a Spreaker show's episodes keep `SpreakerShow` as their `extractor` and `Spreaker` as their key. It is also the key in their download archive entries. |
| `single_format` | `true` for a video that is its own one format, as a yt-dlp extractor that returns `url` and the format's fields on the video itself. The video must list exactly one media. The command line then prints no `formats` list in `-j` and `-J`, and the download in `requested_downloads` keeps only what it adds, as yt-dlp does. The library's JSON keeps the list. |

A video without a `title`, or with an empty one, gets yt-dlp's generic title in its JSON, `<adapter> video #<id>` with `:` written as `-`, and `fulltitle` keeps what the adapter gave; a missing title also warns, as yt-dlp does. `mmrl_result_title` still gives `NULL` then. Generic discovery keeps untitled pages untitled.

A playlist may also set `playlist_count` (the total number of entries, when the site says) and `next_page` (below). MMRL adds `webpage_url`, `original_url`, `webpage_url_basename`, `webpage_url_domain`, `extractor` (the adapter name) and `extractor_key` to every top-level result.

### Media

Each entry in `media`:

| Field | Type | Notes |
| --- | --- | --- |
| `kind` | string | `"video"`, `"audio"` or `"image"` |
| `url` | string | Absolute `http` or `https` URL. Use `mmrl.resolve_url` for relative links. |
| `format_id` | string, optional | Letters, digits, `-`, `_`, `.`, `+`, `@`. Must be unique within the result. When it is missing, MMRL numbers the format as yt-dlp does: by its place in the list sorted worst first by the default order, `0`, `1` and so on. Formats that end up with the same id, given or numbered, become `<id>-0`, `<id>-1` and so on, in that order, as in yt-dlp. An id that is a common extension, such as `mp4`, other than the format's own `ext` gets an `f` in front (`fmp4`), so `-f` does not read it as an extension. |
| `ext` | string, optional | File extension without the dot: letters and digits, with hyphens allowed inside (as `mimetype2ext` gives `"x-unknown"`), or yt-dlp's `unknown_video` or `unknown_audio` for a file it cannot name. MMRL lowercases it. |
| `mime_type` | string, optional | For example `video/mp4` |
| `width`, `height` | number, optional | Pixels. A `height` of 0 is kept, as yt-dlp keeps it for an audio-only rendition. |
| `bitrate_kbps` | number, optional | Kilobits per second |
| `protocol` | string, optional | `"http"` for a plain file, `"hls"` for an M3U8 playlist, `"dash"` for an MPD manifest, `"ism"` for Smooth Streaming, `"mhtml"` for a storyboard (below). When it is missing, MMRL works it out from the extension and `mime_type`, and uses `"http"` otherwise. |
| `protocol_name` | string, optional | For `protocol` `"http"`: `"http"` or `"https"`, the name yt-dlp shows in `protocol` when the extractor gave one itself. Without it, the name follows the URL's scheme. | For `protocol` `"hls"`: `"m3u8"`, yt-dlp's name for an HLS stream it gives to ffmpeg to download (`entry_protocol="m3u8"`); MMRL then downloads it with ffmpeg too, unless the host prefers its own HLS downloader (`--hls-prefer-native`).
| `vcodec`, `acodec` | string, optional | Codec names such as `"avc1.64001F"` or `"mp4a.40.2"`, or `"none"` when the stream has no video or no audio |
| `fps` | number, optional | Frames per second. A float, such as `60.0`, is kept a float in yt-dlp's output, as its m3u8 parser gives it; a whole number given as an integer is written as one. |
| `abr_kbps`, `vbr_kbps` | number, optional | Audio and video bitrates; `bitrate_kbps` is the total |
| `asr` | integer, optional | Audio sample rate in Hz |
| `audio_channels` | integer, optional | |
| `filesize`, `filesize_approx` | integer, optional | Bytes, exact or estimated |
| `duration` | number or `mmrl.null`, optional | Seconds, when one format's length differs from the video's. A whole number given as an integer is written as one. `mmrl.null` is yt-dlp's None, which clears the video's duration when this format is chosen alone. |
| `format_note` | string, optional | Free text such as `"720p"` or `"DASH audio"` |
| `format` | string, optional | yt-dlp's `format`, shown as given, such as `"VBR MP3"`. Without it, MMRL writes `"<format_id> - <resolution> (<format_note>)"`. |
| `language` | string, optional | Language tag |
| `preference` | number, optional | How the site ranks this format, higher is better. Below -1000 hides it from automatic picks, though `-f` can still name it. |
| `quality` | number, optional | The site's own quality score, higher is better |
| `language_preference` | number, optional | As in yt-dlp: 10 when the format is in the language the page is about, -10 when it is not, -1 when unknown |
| `source_preference` | number, optional | Higher for a better source, such as an original upload over a re-encode |
| `dynamic_range` | string, optional | `"SDR"`, `"HDR10"`, `"HDR10+"`, `"HDR12"`, `"HLG"` or `"DV"`. Video formats without it count as SDR. |
| `has_drm` | boolean, optional | `true` for DRM-protected streams. MMRL lists them but never selects them. |
| `aspect_ratio` | number, optional | Width over height, as the site gives it. Without it, MMRL works it out from `width` and `height`. |
| `rows`, `columns` | integer, optional | For a storyboard: how many thumbnails each of its images holds, down and across |
| `ffmpeg_args`, `ffmpeg_args_out` | list, optional | yt-dlp's `downloader_options`: arguments for ffmpeg when it downloads the format, before its input and before its output. Only `{ "-live_start_index", "<whole number>" }` (input) and `{ "-f", "<muxer>" }` (output) are taken, such as `{ "-f", "mp4" }` for an AV1 stream that MPEG-TS cannot hold, so an adapter cannot name a file. |
| `manifest_url` | string, optional | The manifest the format came from, when `url` points elsewhere |
| `format_index` | integer, optional | For `"hls"`: download only the part of the playlist after this many `#EXT-X-DISCONTINUITY` tags, counting from 0. `mmrl.m3u8_formats` sets it when the host asks for split playlists. |
| `fragments` | list, optional | For `"dash"`, `"hls"`, `"ism"` and `"mhtml"`: the pieces to download in order, each `{ url = ... }` or `{ path = ... }` with an optional `duration` in seconds. The manifest helpers fill this in for you. |
| `fragment_base_url` | string, optional | What fragment `path`s are resolved against. Required when any fragment uses `path`. |
| `container` | string, optional | yt-dlp's container hint, such as `"mp4_dash"` or `"webm_dash"` |
| `manifest_stream_number`, `is_dash_periods` | integer, boolean, optional | As yt-dlp's DASH formats have them; `mmrl.mpd_formats` sets both. |
| `is_from_start` | boolean, optional | `true` for a live stream's format that downloads from the stream's start, as an adapter offers when `mmrl.live_from_start()` is true. A live video keeps only these formats with `--live-from-start` and only the others without it, as yt-dlp does. |
| `http_headers` | table, optional | Headers this format's media needs, name to value, such as `{ Referer = page_url }`. They go over the host's headers for every download of the format. The same rules as `mmrl.fetch` headers apply, and `Cookie` is refused: the cookies a site sets are kept and sent by MMRL. |

A video can have `http_headers` too, in the same form: a format with none of its own takes the video's, as in yt-dlp. A playlist can carry them as a yt-dlp playlist dict can: they show in its JSON (`-J`), and its entries don't take them.

These fields feed format sorting, which works like yt-dlp's `-S`. Leave out what the site does not say; MMRL ranks formats by resolution, codecs and bitrates without them.

An `"image"` candidate on an item that also has video or audio is a poster: in JSON it is listed under `thumbnails`, not `formats`.

A storyboard is the exception: an `"image"` candidate with `protocol = "mhtml"` and `fragments`, one `{ url, duration }` for each image of thumbnails, as yt-dlp lists a video's seek previews (`sb0`, `sb1` and so on, with `format_note = "storyboard"`, `ext = "mhtml"`, `width`, `height`, `fps`, `rows` and `columns`). It stays in `formats`. It has no video or audio, so automatic picks pass it by, but `-f sb0` names it.

### Pages

A long playlist can come in pages. Return the first page with a `next_page` token, a string of your choosing, and give the adapter a `page` function. MMRL calls `page(token)` when the host asks for more, and expects another playlist, with a `next_page` of its own if there are still more:

```lua
extract = function(url)
  local list = url:match("/playlist/(%w+)")
  if not list then return nil end
  return { type = "playlist", id = list, title = "My list", entries = fetch_entries(list, 1), next_page = list .. ":2" }
end,

page = function(token)
  local list, n = token:match("^(%w+):(%d+)$")
  n = tonumber(n)
  local entries = fetch_entries(list, n)
  return { type = "playlist", entries = entries, next_page = #entries > 0 and (list .. ":" .. (n + 1)) or nil }
end,
```

Pages that leave out `id` and `title` take them from the playlist.

yt-dlp often reads a list's pages from a generator, only once it has announced the playlist. An adapter that does the same returns the playlist with no `entries` and a `next_page` for the first page, as the SoundCloud adapters do: the first page's messages then come after the playlist's, and when a page fails, the host reports the error with no `[adapter]` in front (yt-dlp raises it outside the extractor), keeps what it already has and ends the list, as yt-dlp does. An error from `page` never has the `[adapter]` prefix, for that reason. Messages printed with `{ once = true }`, and the impersonation warning, stay printed across a playlist's pages. As in yt-dlp, the host knows a list's length when the adapter gave all of it with no `next_page`, and otherwise only once a read has gone past its last entry. For a site that yt-dlp reads from a generator, end a list of one page with a `next_page` whose page is empty, as the Vimeo channel adapters do, so the length stays unknown just as long.

### Comments

Comments can take many requests, so, as in yt-dlp, they are fetched only when the host asks (`MMRL_SELECT_GET_COMMENTS`, yt-dlp's `--write-comments`). Give the adapter a `comments` function. MMRL calls `comments(url, id)` with the video's `webpage_url` and `id`, and expects a list of comments, or `nil` when the site has comments turned off for that video. MMRL logs `[name] Extracted N comments` and sets `comments` and `comment_count`.

Each comment is a table with yt-dlp's fields, all optional except that it needs `text` or `html`: `id`, `parent` (`"root"` for a comment on the video, otherwise the id it replies to), `text`, `html`, `author`, `author_id`, `author_thumbnail`, `author_url`, `timestamp`, `like_count`, `dislike_count`, `start_time`, `end_time`, and the booleans `author_is_verified`, `author_is_uploader`, `is_favorited` and `is_pinned`. A list can hold up to 100,000 comments.

```lua
comments = function(url, id)
  local data = mmrl.json_decode(mmrl.fetch("https://media.example/api/comments/" .. id).body)
  if data.disabled then return nil end
  local out = {}
  for _, c in ipairs(data.items) do
    out[#out + 1] = { id = c.id, parent = c.reply_to or "root", text = c.body, author = c.user, timestamp = c.time }
  end
  return out
end,
```

### Signing in

An adapter for a site with accounts sets `netrc_machine` (yt-dlp's `_NETRC_MACHINE`: letters, digits, `.`, `-` and `_`, not starting with `-` or `_`) and a `login` function. Before the first discovery, MMRL works out the login as yt-dlp does: the host's username and password, or else the `.netrc` entry for `netrc_machine`, read from a file or from the output of the host's netrc command. When there is a username, MMRL calls `login(username, password, url)`, where `url` is the page about to be discovered. `login` signs in with `mmrl.fetch` and keeps what it needs, such as a flag that it signed in. The cookies the site sets are kept by the instance. If `login` raises an error, discovery stops with it and the next discovery tries again. An adapter with no `login` function is never given a username; when the host gives one anyway, MMRL warns, as yt-dlp does.

```lua
local signed_in = false

return {
  name = "example",
  hosts = { "media.example" },
  netrc_machine = "example",

  login = function(username, password, url)
    mmrl.report("Signing in as " .. username)
    local r = mmrl.fetch("https://media.example/login",
      { method = "POST", body = "user=" .. username .. "&pass=" .. password })
    if r.status ~= 200 then mmrl.fail("Wrong username or password") end
    signed_in = true
  end,

  extract = function(url)
    local id = url:match("/watch/(%w+)$")
    if not id then return nil end
    if not signed_in then
      mmrl.fail("This video is only available for registered users. " .. mmrl.login_hint(), id)
    end
    -- ...
  end,
}
```

`tests/fixtures/cli_site/localmembers.lua` is a complete example, with a two-factor code and a video password.

An adapter may also have an `initialize(url)` function, yt-dlp's `_real_initialize`, for setting up a session that needs no account: MMRL calls it once per instance, after the login, before the adapter's first discovery, with that discovery's URL. It can fetch, read and set cookies and warn; an error in it ends that discovery, and the next one calls it again. `adapters/reddit.lua` uses it to get the cookie Reddit's API asks for.

### Search

An adapter that can search sets `search_prefix` (2 to 32 lowercase letters or `_`, unique across the directory, and not a prefix of another adapter's) and a `search` function. A host asks for `"<prefix>:<query>"` (one result), `"<prefix>10:<query>"` (ten) or `"<prefix>all:<query>"`, as with yt-dlp's `ytsearch`. MMRL calls `search(query, limit)`, where `limit` is the count asked for or `nil` for "all", and expects a playlist. Either way the host pages with `mmrl_discover_more`; for a count, MMRL trims the page that reaches it and ends the list there, as yt-dlp's `islice` over a search's results. An adapter that only searches may list no `hosts` (it still needs an `extract` function, which MMRL never calls). The result's `webpage_url` is the search itself, such as `"scsearch10:cats"`, as in yt-dlp. Searches return `"url"` entries in most adapters, so that each result is discovered only if the host wants it.

## What adapters can use

Adapters get Lua's `string`, `table`, `math`, `utf8` and `coroutine` libraries and the safe base functions (`pairs`, `ipairs`, `pcall`, `error`, `tonumber`, `setmetatable` and so on). They do not get `io`, `os`, `package`, `require`, `debug`, `load`, `loadfile`, `dofile`, `print`, `collectgarbage` or `string.dump`, so an adapter cannot touch files, run programs, load native modules or load code from strings.

MMRL adds a global `mmrl` table:

| Function | Returns |
| --- | --- |
| `mmrl.fetch(url [, options])` | A response table (below). Raises an error if the request fails or a limit is reached. A non-2xx status is not an error unless you ask for `require_ok`; check `status`. `url` is http(s), a `data:` URL, or a `file:` URL when the caller turned on file URLs. |
| `mmrl.resolve_url(base, ref)` | `ref` resolved against `base` as a browser would, or `nil` if the result is not a URL mmrl reads. Removes `.` and `..` segments. An http(s) base gives only http(s) URLs; a `file:` base also gives `file:` URLs; a `data:` base gives only an absolute `data:` ref. |
| `mmrl.json_decode(text [, options])` | The decoded value. Objects and arrays become tables, JSON `null` becomes `mmrl.null`, whole numbers become Lua integers when they fit. `NaN`, `Infinity` and `-Infinity` are read, as Python's `json` reads them. Raises an error on invalid JSON. `options` takes `ignore_extra` (read the first value and ignore what follows it, as yt-dlp's `_search_json` does) and `strict = false` (allow control characters inside strings). |
| `mmrl.html_unescape(text)` | Text with every HTML5 named character reference and every numeric one decoded, as yt-dlp's `unescapeHTML`. A reference it does not know stays as it is. |
| `mmrl.parse_codecs(text)` | yt-dlp's `parse_codecs`: a table with `vcodec`, `acodec`, `dynamic_range` and `scodec` for a codecs string such as `"avc1.64001F, mp4a.40.2"` or `"h264"`, each `"none"` where the string names no such stream. Empty when no codec is known. |
| `mmrl.adapter_for(url)` | The name of the adapter that would handle `url`, or `nil` (generic discovery does not count). Useful to decide whether an embedded player is worth a `"url"` result. |
| `mmrl.m3u8_formats(text, url [, options])` | Two tables, `media` and `subtitles`, from an HLS playlist, ready to return; or `nil` and a message. `url` is where the playlist came from. |
| `mmrl.mpd_formats(text, url [, options])` | The same for a DASH manifest, with each format's fragments filled in. `url` can be `""` for a manifest that came inside a page or an API answer, as yt-dlp's `_parse_mpd_formats` without an `mpd_url`: its formats then have no `manifest_url`, and only the manifest's own absolute BaseURLs. |
| `mmrl.ism_formats(text, url [, options])` | The same for a Smooth Streaming manifest. |
| `mmrl.report(text)` | Shows `[name] text`, as yt-dlp's `to_screen`. |
| `mmrl.warn(text [, video_id [, options]])` | Shows the warning `[name] video_id: text`, as yt-dlp's `report_warning`. With `{ report = true }`, the warning ends with the request to report the issue, as yt-dlp's warnings for something an extractor expected to find. With `{ once = true }`, the same warning shows only once in a discovery, as yt-dlp's `only_once`. |
| `mmrl.keys(t)` | The keys of `t` in order: for a table from `json_decode`, the order of the JSON object, as a Python dict keeps it; then whole-number keys in order, then the other string keys sorted. For walking a decoded object as a yt-dlp extractor walks its dict. |
| `mmrl.ordered()` | An empty table that keeps its keys in the order they are first set, as a Python dict does: `mmrl.keys`, `mmrl.json_encode`, the result's subtitle languages and the fields of a thumbnail or chapter follow that order. |
| `mmrl.json_encode(value)` | Python's `json.dumps(value)` with its defaults: `", "` and `": "` between items, ASCII only. A table from `json_decode` keeps its order and its kind (an empty object stays `{}`); other tables are arrays when their keys are exactly 1 to n, objects otherwise. `mmrl.null` is `null`. |
| `mmrl.get_cookies(url)` | Cookie name to value for the cookies a request to `url` would send, as yt-dlp's `_get_cookies`: the host's cookies and the ones sites have set. |
| `mmrl.set_cookie(domain, name, value [, options])` | yt-dlp's `_set_cookie`: a cookie for `domain` (a leading `.` for its subdomains too) that later requests send. `options` takes `path` (`"/"` by default), `secure` and `expire_time`. |
| `mmrl.clear_cookie(domain, name [, path])` | Removes that cookie (`path` is `"/"` by default), as yt-dlp's `cookiejar.clear(domain=, path=, name=)`. Nothing happens when there is none. For cookies that no longer work, such as an expired sign-in. |
| `mmrl.raise_no_formats(text [, video_id [, options]])` | yt-dlp's `raise_no_formats`: stops the discovery with `[name] video_id: text` as a video without media, unless the host ignores that error (`--ignore-no-formats-error`); then it only warns, and the adapter goes on to return the video with an empty `media` list. `options.temp_id` is the id the error names when no `video_id` is given, as yt-dlp's error takes the id it reads from the URL while its warning names none. |
| `mmrl.debug(text)` | Shows `[name] text` at debug level, as yt-dlp's `write_debug` (seen with `--verbose`). |
| `mmrl.fail(text [, video_id [, options]])` | Stops the discovery with the error `[name] video_id: text`, shown as is, as yt-dlp's `ExtractorError` with `expected=True`. For a reason that comes from the site, such as a sign-in that is needed. With `{ expected = false }`, the error ends with yt-dlp's note asking for a bug report, pointing to mmrl's issue tracker: for a page the adapter cannot read. With `{ bare = true }`, the error is `text` alone, with no adapter name or id, as an error yt-dlp passes on from its network layer, such as "HTTP Error 429: Too Many Requests". |
| `mmrl.unsupported(url)` | yt-dlp's `UnsupportedError`: stops the discovery with `Unsupported URL: url` and `MMRL_ERR_UNSUPPORTED`, for a page the adapter matched but holds nothing it can read. As in yt-dlp, the message names neither the adapter nor an id. |
| `mmrl.returned_nothing()` | yt-dlp's extractor that returns None, such as an album that holds no video with the asked id: stops the discovery with `MMRL_ERR_NOTHING` and `Extractor name returned nothing; please report this issue ...`, which the command line prints as a warning, ending the URL with no error. |
| `mmrl.login_info([machine])` | The username and password for `machine` (the adapter's `netrc_machine` by default), worked out as for `login`, or `nil`. |
| `mmrl.twofactor([note])` | The two-factor code: the host's (`--twofactor`), or else the host asks the user "Type `note` and press [Return]: ". The note is "two-factor verification code" by default. Raises an error if there is no way to ask. |
| `mmrl.twofactor_given()` | The host's two-factor code (`--twofactor`), or `nil` when it gave none. Nobody is asked, as yt-dlp's `get_param('twofactor')`. |
| `mmrl.cache_load(section, key [, default [, options]])` | yt-dlp's `cache.load`: the data stored under `section` and `key`, or `default` (`nil` without one) when the host keeps no cache or holds nothing there. A file written by a version older than `options.min_ver` gives `nil`, as yt-dlp's does. `section` may hold only letters, digits, `_`, `.` and `-`. |
| `mmrl.cache_store(section, key, data)` | yt-dlp's `cache.store`: keeps `data` (anything `json_encode` takes) for later runs. Does nothing when the host keeps no cache; a file that cannot be written is a warning. |
| `mmrl.video_password()` | The host's video password (`--video-password`), or `nil`. |
| `mmrl.no_playlist()` | True when the host asks for just the video of a URL that names both a video and its playlist (`--no-playlist`). |
| `mmrl.ignore_no_formats_error()` | True when the host keeps a video without media and only warns (`--ignore-no-formats-error`), as yt-dlp's `ignore_no_formats_error` param. |
| `mmrl.configuration_arg(key [, default [, options]])` | yt-dlp's `_configuration_arg`: the list of strings the host gave for `key` under this adapter's `--extractor-args`, lowercased, or `default` (an empty list without one) when it gave none. `options.ie_key` names the extractor key to read, lowercase, as yt-dlp's `ie_key`; `options.casesense = true` keeps the values' case. |
| `mmrl.live_from_start()` | `true` when the host asks for live streams from their start (`--live-from-start`, `live_from_start` in `mmrl_config`, ABI 31). |
| `mmrl.extractor_retries()` | How many times to retry a request the site refused for now (`--extractor-retries`, 3 by default); `math.huge` for "infinite". |
| `mmrl.report_retry(text, count, retries)` | yt-dlp's `RetryManager.report_retry` for an extractor: warns "[name] text. Retrying (count/retries)..." and waits as `--retry-sleep extractor:...` says before the adapter tries again. |
| `mmrl.check_formats()` | False when the host asks not to check formats (`--no-check-formats`), as yt-dlp's `check_formats` param set to `False`. An adapter that tests its media URLs with extra requests before it lists them skips the test then and lists the URL as it is. |
| `mmrl.http_error(response [, options])` | The error `require_ok` gives for a refused response, "[name] id: note: HTTP Error 404: Not Found (caused by <HTTPError 404: Not Found>)", for an adapter that reads the body of a refused response first, as an extractor that catches the `HTTPError` does. `options` takes `note` ("Unable to download webpage" by default) and `video_id`. It ends discovery; with `fatal = false` it shows the same text as a warning and returns `nil`, as yt-dlp's `report_warning(e.msg)`. |
| `mmrl.want_subtitles()` | True when the host asks for subtitles (`--write-subs`, `--list-subs`). An adapter that needs extra requests for subtitles makes them only then, as yt-dlp does, and otherwise returns an empty `subtitles` table. |
| `mmrl.yes_playlist(playlist_id, video_id [, options])` | yt-dlp's `_yes_playlist`: true when the adapter should give the playlist, false for just the video, and shows yt-dlp's note on which it does ("Downloading just the video ... because of --no-playlist" or "Downloading playlist ... - add --no-playlist to download just the video ..."). `options.playlist_label` and `options.video_label` change the words "playlist" and "video". Pass `true` for an id to leave it out of the note. |
| `mmrl.age_limit()` | The viewer's age the host set (`--age-limit`), or `nil` for no limit. |
| `mmrl.age_restricted(content_limit)` | yt-dlp's `_is_age_restricted`: true when content meant for `content_limit` and up is above the host's age limit. False with no limit or no `content_limit`. |
| `mmrl.country_name(code)` | The English name of an ISO 3166 two-letter country code, from yt-dlp's table, or `nil`. |
| `mmrl.geo_restricted(text [, video_id [, options]])` | Stops the discovery as yt-dlp's `raise_geo_restricted` does with `--no-geo-bypass`: `text`, then "This video is available in ..." for `options.countries` (two-letter codes) and the note to use a VPN or a proxy. mmrl never fakes the viewer's address to get around the block. With `{ metadata_available = true }` and the host's `--ignore-no-formats-error`, it only warns `text` and returns, and the adapter goes on to give the video without media, as yt-dlp does. |
| `mmrl.login_hint([method])` | yt-dlp's hint on how to give an account, for error messages: `any`, `password`, `cookies`, `session_cookies` or `none`. The default is `any` for an adapter that can sign in and `cookies` for one that can't. |
| `mmrl.urlhandle_detect_ext(response [, default])` | yt-dlp's `urlhandle_detect_ext`: the extension of the file a response holds, from the file name in `Content-Disposition` (`filename*` first), then `x-amz-meta-name`, then `x-amz-meta-file-type`, then the content type, or `default`. |
| `mmrl.null` | A value that stands for JSON `null`. |

The manifest helpers follow yt-dlp's `_extract_m3u8_formats`, `_extract_mpd_formats` and `_extract_ism_formats` and are checked against them. They take an `options` table with `id` (yt-dlp's `m3u8_id`, `mpd_id` or `ism_id`, used as the start of each format id), `ext` (HLS only), `preference`, `quality` and `live` (HLS only). They can only be called from `extract`. You fetch the manifest yourself, so you choose its headers. When the host sets `hls_split_discontinuity` (`--hls-split-discontinuity`), `mmrl.m3u8_formats` fetches each media playlist a master playlist names, with no extra headers, and those fetches count toward the discovery's fetch limit. When the host sets `ignore_dynamic_mpd`, `mmrl.mpd_formats` finds no formats in a live DASH manifest.

```lua
local r = mmrl.fetch(manifest_url, { require_ok = true })
local media, subtitles = mmrl.m3u8_formats(r.body, r.url, { id = "hls" })
if media == nil then error(subtitles) end
return { id = id, title = title, media = media, subtitles = subtitles }
```

DRM-protected formats come back with `has_drm = true`. They are listed but never selected or downloaded.

Adapters never open network connections. `mmrl.fetch` checks the URL and the options, then asks the host's fetch callback, or the built-in transport, to make the request. URLs with credentials (`user:password@`) are refused, the fragment is never sent, and bytes outside printable ASCII are percent-encoded.

### Regular expressions

yt-dlp's site code finds what it needs in pages with Python's `re`, so adapters get the same language: named groups, backreferences, lookahead and lookbehind, atomic groups, possessive repeats, conditionals and inline flags, matched a character at a time as Python matches `str` patterns. A pattern and its matches can be copied from a yt-dlp extractor as they are. Lua's own `string.find` patterns still work too.

| Function | Returns |
| --- | --- |
| `mmrl.re_search(pattern, text [, flags [, init]])` | A match table, then where the match starts and ends in `text`, as `string.find` gives them; or `nil`. As `re.search`. |
| `mmrl.re_match(pattern, text [, flags [, init]])` | The same, for a match that starts at `init` (`re.match`). |
| `mmrl.re_fullmatch(pattern, text [, flags [, init]])` | The same, for a match from `init` to the end of the text (`re.fullmatch`). |
| `mmrl.re_findall(pattern, text [, flags])` | A list as `re.findall` gives it: the whole matches, the text of the one group, or a list of the groups' texts, with `""` for a group that took no part. |
| `mmrl.re_gmatch(pattern, text [, flags])` | An iterator over the matches, as `re.finditer`, for `for m, s, e in mmrl.re_gmatch(...)`. |
| `mmrl.re_sub(pattern, repl, text [, count [, flags]])` | The new text and the number of replacements, as `re.subn`. `repl` is a template with `\1`, `\g<1>` and `\g<name>`, or a function that takes a match table and returns a string. A `count` of 0 replaces every match. |
| `mmrl.re_split(pattern, text [, maxsplit [, flags]])` | A list as `re.split` gives it, with `mmrl.null` for a group that took no part. |
| `mmrl.re_escape(text)` | `text` with every character that means something in a pattern escaped, as `re.escape`. |

A match table holds the whole match at `[0]`, each group at its number and each named group under its name. A group that took no part in the match is left out, so it reads as `nil`, where Python gives `None`. `flags` is a string of letters: `a` (`re.ASCII`), `i` (`re.IGNORECASE`), `m` (`re.MULTILINE`), `s` (`re.DOTALL`), `u` (`re.UNICODE`) and `x` (`re.VERBOSE`); inline flags such as `(?i)` work too. Positions are byte positions, as everywhere in Lua, so `init` and the start and end count from 1 and the end is inclusive; a match never starts or ends inside a UTF-8 character.

```lua
local m = mmrl.re_search([[<meta[^>]+property=(["'])og:title\1[^>]+content=(["'])(?P<content>.+?)\2]], page)
local title = m and mmrl.html_unescape(m.content)
local data = mmrl.json_decode(mmrl.re_search([[(?s)window\.__DATA__\s*=\s*({.+?})\s*;?\s*</script>]], page)[1])
```

A pattern Python refuses raises an error with Python's own reason, such as `mmrl.re_search: multiple repeat at position 2`. Matching is checked against Python 3.13's `re` (`tests/tools/gen_regex_vectors.py`). Where it differs:

- `\N{name}` escapes are refused, as mmrl carries no table of Unicode character names. Write the character itself, or `\u` and `\U` escapes.
- A match that takes more than 50 million steps, or has to remember more than 8 million places to go back to, ends the call with `MMRL_ERR_LIMIT` instead of running on. Python would keep going.
- A repeat count above 100,000, such as `a{200000}`, or a pattern that grows past half a million instructions once its counted repeats are written out, is refused. Python allows counts up to about four billion.
- Case-insensitive matching and `\d`, `\w` and `\s` follow the Unicode data of Python 3.13 (Unicode 15.1), whatever Python yt-dlp runs on.

### Page helpers

yt-dlp's extractors lean on a set of helpers from `InfoExtractor` and `yt_dlp.utils` to read pages. Adapters get the same helpers in the `mmrl` table, with the same names, built on the regular expressions above, so code copied from an extractor needs only Lua's syntax. Python's keyword arguments become an `options` table, and `default=None` is written `default = mmrl.null`.

| Function | As yt-dlp's |
| --- | --- |
| `mmrl.search_regex(pattern, text, name [, options])` | `_search_regex`. `pattern` is a pattern or a list of them, tried in turn. Returns the first group that took part, or the `group` you name (a number, a name, or a list, which gives several values). Not found: `default` if given; otherwise, with `fatal` (the default), discovery ends with "Unable to extract `name`"; with `fatal = false`, a warning and `nil`. `options` also takes `flags`. |
| `mmrl.html_search_regex(pattern, text, name [, options])` | `_html_search_regex`: the same, with the result passed through `clean_html`. |
| `mmrl.og_search_property(prop, html [, name [, options]])` | `_og_search_property`. `prop` may be a list. |
| `mmrl.og_search_title(html [, options])`, `og_search_description`, `og_search_thumbnail`, `og_search_url` | `_og_search_title` and the rest. The title is not fatal unless asked, the URL is fatal unless told otherwise, and the description and thumbnail never are. |
| `mmrl.og_search_video_url(html [, options])` | `_og_search_video_url`, with `name` and `secure` (true by default, which tries `og:video:secure_url` first). Fatal unless told otherwise. |
| `mmrl.html_extract_title(html [, options])` | `_html_extract_title`: the page's `<title>`. |
| `mmrl.html_search_meta(name, html [, display_name [, options]])` | `_html_search_meta`: a `<meta>` tag's `content` by its `name`, `property`, `itemprop` or `http-equiv`. Not fatal unless asked. |
| `mmrl.parse_json(text, video_id [, options])` | `_parse_json`: the decoded value, read as `json_decode` with `strict = false`. Where the text does not parse, it ends discovery with "[name] video_id: Failed to parse JSON (caused by JSONDecodeError(...))", carrying Python's own message, such as "Expecting value in '<html>': line 1 column 1 (char 0)". `options` takes `fatal = false` (warn "errnote: message" and return `nil`), `errnote` ("Failed to parse JSON" by default; `false` for no warning), `transform_source` (a function the text goes through first) and `ignore_extra` (read the first value and ignore what follows). |
| `mmrl.search_json(start_pattern, text, name [, options])` | `_search_json`: the JSON value that follows `start_pattern`, read up to its own end. `options` takes `end_pattern`, `contains_pattern`, `fatal`, `default`, `video_id` and `transform_source` (a function that gets the text before it is read). With no `default`, a value that is not found gives an empty table. |
| `mmrl.search_nextjs_data(html, video_id [, options])` | `_search_nextjs_data`: the JSON in a page's `__NEXT_DATA__` script. `options` takes `fatal` and `default`. |
| `mmrl.js_to_json(code [, vars [, options]])` | `js_to_json`: JavaScript object text, as pages carry it in `<script>` tags, turned into JSON for `json_decode`: unquoted keys, single-quoted and template strings, hex and octal numbers, comments, trailing commas, `undefined`, `!0`, `new Map(...)` and the like. `vars` maps names to the JSON text that stands in for them; `options.strict = true` raises an error for a name it does not know, as yt-dlp's `strict=True`. Pass it as `transform_source` to `search_json`. |
| `mmrl.mimetype2ext(mt [, default])` | `mimetype2ext`: the file extension for a MIME type, such as `"mp4"` for `"video/mp4"` or `"m3u8"` for `"application/x-mpegURL"`, with yt-dlp's table. A type the table does not know gives `default` when one is given (`mmrl.null` for `nil`), and its subtype otherwise. A value that is not a string gives `default`, or `nil`. |
| `mmrl.extract_attributes(html)` | `extract_attributes`: the attributes of the first tag in `html`, as a table. Names are lowercase, entities in values are read, the last of a repeated name wins, and an attribute with no value is `mmrl.null`. |
| `mmrl.get_element_text_and_html_by_tag(tag, html)` | `get_element_text_and_html_by_tag`: the content and the whole of the first `tag` element, as two values. |
| `mmrl.get_elements_text_and_html_by_attribute(attribute, value, html [, options])` | `get_elements_text_and_html_by_attribute`: a list of `{content, whole}` pairs, one for each element whose `attribute` is `value`. `options` takes `tag` (a pattern for the tag name) and `escape_value` (false to read `value` as a pattern). |
| `mmrl.get_element_by_attribute(attribute, value, html [, options])`, `get_element_html_by_attribute`, `get_elements_by_attribute`, `get_elements_html_by_attribute` | The same names: the content (entities read, surrounding quotes taken off) or the whole element, of the first match or of all. |
| `mmrl.get_element_by_class(class, html)`, `get_element_html_by_class`, `get_elements_by_class`, `get_elements_html_by_class` | The same, for elements with `class` among their classes. |
| `mmrl.get_element_by_id(id, html [, options])`, `get_element_html_by_id` | The same, for the element with that `id`. |
| `mmrl.clean_html(html)` | `clean_html`: tags taken out, `<br>` and paragraph breaks as new lines, entities read, white space trimmed. |
| `mmrl.int_or_none(v [, scale \| options])` | `int_or_none`, with `scale`, `invscale`, `default` and `base`. Reads text as Python's `int()` does: signs, spaces, `_` between digits and digits of any script. |
| `mmrl.float_or_none(v [, scale \| options])` | `float_or_none`, with `scale`, `invscale` and `default`. |
| `mmrl.str_to_int(v)` | `str_to_int`: `"1,234"` gives 1234. |
| `mmrl.parse_count(text)` | `parse_count`: `"1.5M views"` gives 1500000. |
| `mmrl.parse_filesize(text)` | `parse_filesize`: `"1.5 MiB"` gives 1572864. |
| `mmrl.parse_duration(text)` | `parse_duration`: seconds from `"1:02:03"`, `"PT1H2M3S"`, `"3 min"` and the other forms yt-dlp reads. |
| `mmrl.unified_strdate(text [, day_first])` | `unified_strdate`: `"YYYYMMDD"`. `day_first` is true by default. |
| `mmrl.unified_timestamp(text [, day_first [, tz_offset]])` | `unified_timestamp`: seconds since 1970, with `tz_offset` in hours for a time with no zone. |
| `mmrl.parse_iso8601(text [, delimiter [, timezone]])` | `parse_iso8601`, with `timezone` in seconds east of UTC for a time with no zone. |
| `mmrl.url_or_none(v)`, `mmrl.strip_or_none(v [, default])`, `mmrl.determine_ext(url [, default_ext])` | The same names. |
| `mmrl.urljoin(base, path)` | yt-dlp's `urljoin`: `path` as it is when it has a scheme or starts `//`, `nil` when `base` is not an http(s) or `//` URL, else Python's `urljoin`. |
| `mmrl.parse_qs(url [, options])` | yt-dlp's `parse_qs`: the query of `url` as a table of lists, `{a = {"1", "3"}, b = {"2"}}`. `options` are those of `mmrl.urllib.parse_qs`. |
| `mmrl.update_url_query(url, query [, options])` | `update_url_query`: `url` with `query` added to its query, replacing values of the same names. `query` is a list of `{name, value}` pairs, or a table keyed by name (added in order of name). A value can be a list, giving the name once for each. `options` takes `safe`. |
| `mmrl.update_url(url, options)` | `update_url`: `options` takes `query_update` and `safe` as above, and `scheme`, `netloc`, `path`, `params`, `query` and `fragment` to replace. |
| `mmrl.url_basename(url)`, `mmrl.base_url(url)` | The same names. `base_url` gives `nil` where yt-dlp's raises an error. |
| `mmrl.sanitize_url(url [, options])`, `mmrl.proto_relative_url(url [, scheme])` | `sanitize_url` (with `scheme`, `"http"` by default) and `_proto_relative_url` (`scheme` with its colon, `"https:"` by default). |
| `mmrl.truncate_string(s, left [, right])` | `truncate_string`: `s` cut to `left` characters, ending in `...`, with the last `right` characters kept. Counts characters, not bytes. |
| `mmrl.str_or_none(v [, default])` | `str_or_none`: numbers and booleans as Python writes them. |
| `mmrl.join_nonempty(values [, options])` | `join_nonempty(*values)`: `values` is a list, which may have holes where a value is `nil`. Empty text, 0, `false`, `nil`, `mmrl.null` and empty tables are left out. `options` takes `delim` (`"-"`). |
| `mmrl.bug_reports_message([before])` | yt-dlp's `bug_reports_message(before)`: the request to report the issue on mmrl's tracker, after `before` (`";"` by default) and a space. It starts with a capital letter when `before` is empty or ends a sentence. For an error that asks for a report in the middle of its own text. |
| `mmrl.format_field(obj, field, template [, options])` | `format_field`: `field` is a key, or a list of keys or key paths tried in turn. `template` takes `%s`, `%d` and `%%`. `options` takes `ignore`, `default` and `func`. |
| `mmrl.strftime_or_none(timestamp [, format [, default]])` | `strftime_or_none`: a timestamp, or a `"YYYYMMDD"` date, written with `format` (`"%Y%m%d"`), in UTC. |
| `mmrl.local_strftime(timestamp, format)` | A timestamp in the local time zone, written with `format`, as Python's `datetime.fromtimestamp(timestamp, UTC).astimezone().strftime(format)`; `nil` for a time the system cannot write. |
| `mmrl.time()` | Python's `time.time()`: seconds since 1970, with a fraction. A host can set the clock with `clock` in `mmrl_config` (ABI 34), such as a fixed time for tests. |
| `mmrl.merge_dicts(a, b, ...)` | `merge_dicts`: for each key, the first value that is not `nil` or `mmrl.null`; an empty text gives way to a later text. |
| `mmrl.qualities(ids)` | `qualities`: a function that gives the place of a quality name in `ids`, or -1 for one not there. |
| `mmrl.smuggle_url(url, data)`, `mmrl.unsmuggle_url(url [, default])` | `smuggle_url` and `unsmuggle_url`: data carried in a URL's `#__youtubedl_smuggle=` fragment. `unsmuggle_url` gives the URL and the data, or `default` when there is none. |
| `mmrl.b64encode(text)`, `mmrl.b64decode(text [, urlsafe])` | Base64, as Python's `base64.b64encode` and `b64decode` read it: characters outside the alphabet are skipped and padding must be right. |
| `mmrl.jwt_decode_hs256(jwt)` | `jwt_decode_hs256`: the payload of a JSON Web Token, decoded without checking its signature. |
| `mmrl.yield_json_ld(html, video_id [, options])` | `_yield_json_ld`: each JSON-LD object in the page's `<script type="application/ld+json">` tags. `options` takes `fatal` and `default`. |
| `mmrl.json_ld(objects, video_id [, options])`, `mmrl.search_json_ld(html, video_id [, options])` | `_json_ld` and `_search_json_ld`: what the JSON-LD says about the video, with yt-dlp's field names. `options` takes `expected_type`, `fatal` and `default`. Fields such as `url`, `ext`, `filesize`, `tbr`, `width` and `height` describe a format, so an adapter keeps only those it can use. |
| `mmrl.urllib.urlsplit(url [, scheme [, allow_fragments]])`, `urlparse` | Python's `urllib.parse.urlsplit` and `urlparse`, as a table with `scheme`, `netloc`, `path`, (`params`,) `query` and `fragment`. A bad bracketed host raises Python's error. |
| `mmrl.urllib.urlunsplit(parts)`, `urlunparse`, `urljoin(base, url [, allow_fragments])` | The same functions, taking the tables above. |
| `mmrl.urllib.quote(text [, safe])`, `quote_plus`, `unquote`, `unquote_plus` | The same functions, with UTF-8 and `errors="replace"`. |
| `mmrl.urllib.parse_qsl(qs [, options])`, `parse_qs`, `urlencode(query [, doseq [, safe]])` | The same functions. `options` takes `keep_blank_values`, `strict_parsing`, `max_num_fields` and `separator`. `parse_qsl` gives a list of `{name, value}` pairs; `urlencode` takes `query` as `update_url_query` does. |

```lua
local title = mmrl.og_search_title(page) or mmrl.html_extract_title(page)
local data = mmrl.search_json([[window\.__INITIAL_STATE__\s*=]], page, "initial state", { video_id = id })
local views = mmrl.parse_count(mmrl.html_search_regex([[<div class="views">([^<]+)</div>]], page, "views", { fatal = false }))
```

The helpers are checked against yt-dlp 2026.12.12 on 6,229 cases, handwritten and generated (`tests/tools/gen_helper_vectors.py`): values, warnings and errors. The element helpers are checked on 1,217 more (`tests/tools/gen_element_vectors.py`), and the URL helpers on 2,110 against Python 3.13 and yt-dlp (`tests/tools/gen_url_vectors.py`). All match. Where they differ:

- A fatal helper that finds nothing ends discovery with yt-dlp's note asking for a bug report, which points to mmrl's issue tracker in place of yt-dlp's.
- When `search_json` finds text it cannot read, its warning ends "Failed to parse JSON: " and mmrl's own reason, not Python's.
- A numeric reference to a lone surrogate, such as `&#xD800;`, gives U+FFFD, since UTF-8 cannot hold a surrogate.
- A format without a `format_id` is numbered by its place in the default sort order. yt-dlp sorts by the user's `-S` first, so with `-S` its numbers can differ.
- JSON that Python's `json` refuses gets mmrl's own error text, not Python's.
- Pages that answer with a "Client Challenge", which yt-dlp gets past by impersonating a browser's TLS, fail with yt-dlp's message for when no impersonation target is available. mmrl does not impersonate browsers.
- Text naming a whole number past 64 bits gives `nil` from `int_or_none`; a float past 64 bits stays a float, as `json_decode` keeps one.
- Where Python raises an error for a bad value, such as an overflow, the helper gives `nil`.
- Dates are read with English month and day names, as yt-dlp reads them in the C locale.
- A Python dict keeps the order its keys were added in; a Lua table does not. So a query given as a table keyed by name is added in order of name, and `parse_qs` gives a table with no order. Give a list of pairs to choose the order.
- `str_or_none`, `join_nonempty`, `format_field` and `urlencode` write numbers, booleans and `mmrl.null` (as `None`) as Python does, but raise an error for a table, which Python would write as a dict or list.
- `urlsplit` does not make Python's check of a host that is not ASCII under NFKC normalization.
- The element helpers read markup as Python 3.13's `html.parser` does, fed in the same pieces, whatever Python yt-dlp runs on. Where Python's parser gives up, they raise an error with its text, such as "closing div tag not found"; an element closed in its own opening tag, such as `<div/>`, raises "the element closed in its opening tag", where Python's error has no text.

### Fetch options

| Option | Type | Meaning |
| --- | --- | --- |
| `method` | string | `"GET"` (the default), `"POST"` or `"HEAD"`. A `body` without a method means `"POST"`. |
| `headers` | table | Header name to value, for example `{ Referer = page.url, Range = "bytes=0-1023" }`. Headers that belong to the connection (`Host`, `Content-Length`, `Transfer-Encoding`, `Connection` and similar) are refused, and so are values with line breaks. |
| `body` | string | The POST body. Set `Content-Type` in `headers` to match. |
| `max_bytes` | integer | A smaller size limit for this response than the host's `max_response_bytes`. |
| `truncate` | boolean | Past the size limit, keep the first bytes and set `truncated` instead of failing. |
| `require_ok` | boolean | Fail with `MMRL_ERR_FETCH` ("HTTP 404 from ...") unless the status is 2xx. |
| `note` | string | With `require_ok`, what yt-dlp's `_download_json` would say failed, such as "Unable to download JSON metadata". A refused status then ends discovery with yt-dlp's text: "[name] id: note: HTTP Error 404: Not Found (caused by <HTTPError 404: Not Found>)". |
| `video_id` | string | The id that goes before `note` in that message. |
| `expected_status` | integer or list | Statuses that count as success for `require_ok` and `fatal`, as yt-dlp's `expected_status`, for an API that answers an error as JSON. |
| `impersonate` | boolean | The request would like browser impersonation. mmrl does not impersonate a browser: it shows yt-dlp's warning for a missing impersonation target (once) and sends the request as usual. |
| `fatal` | boolean | `false` is yt-dlp's `fatal=False`: a request that fails, or a status that is not 2xx, warns `[name] video_id: note: reason` (`note` is "Unable to download webpage" by default) and `mmrl.fetch` returns `nil`. |
| `warn` | boolean | With `fatal = false`, `false` shows no warning: `mmrl.fetch` returns `nil` and the reason, such as "HTTP Error 404: Not Found", for an adapter that reports it itself, as an extractor that catches the `ExtractorError`. |

### Response fields

| Field | Meaning |
| --- | --- |
| `status` | The HTTP status code |
| `url` | The final URL after redirects |
| `body` | The body, as a string of bytes |
| `headers` | Header names in lowercase to values. A header sent more than once is joined with `", "`. |
| `content_type` | The media type from `Content-Type`, lowercased and without parameters, or `nil` |
| `truncated` | `true` if `truncate` cut the body short |

## Generic discovery

When no adapter lists a URL's host, MMRL runs its built-in generic adapter (`src/generic.lua`, compiled into the library). It recognizes a direct link to a media file, playlist or picture by its content type or extension, and on an HTML page it reads `<video>`, `<audio>` and `<source>` tags, Open Graph and Twitter card tags, and JSON-LD `VideoObject` and `AudioObject` data. When a page has no media of its own, it looks for embedded players (`<iframe>`, `<embed>`, `og:video` and `twitter:player` pages) on sites an adapter handles: one becomes a `"url"` result that MMRL follows, several become a playlist of `"url"` entries. Players from sites no adapter knows, such as adverts, are ignored. A site that builds its player in script needs an adapter of its own. The name `generic` is reserved, and hosts can turn generic discovery off with `disable_generic`.

## Limits

Each adapter runs in its own Lua state. These limits are set by the host (see [Getting started](getting-started.md#limits)):

- Memory per adapter state.
- Lua VM instructions per call. Once the limit is reached, every further instruction raises an error, so wrapping a loop in `pcall` does not get around it.
- Fetches per discovery, and bytes per response.
- Steps per regular expression match (see [Regular expressions](#regular-expressions)).

Reaching any of them ends the call with `MMRL_ERR_LIMIT`. The limits protect the host from an adapter bug or an unexpectedly large page; they are not a reason to load adapters you do not trust.

## Testing an adapter

Each new adapter needs:

- A small synthetic or redistributable page fixture under `tests/fixtures/pages/<host>/`.
- An expected positive result and a no-match case in `tests/discover_test.c`.

`tests/fixtures/adapters/catalog/catalog.lua` shows metadata, playlists with pages, search and `"url"` results without fetching anything.

The test fetch callback serves `https://<host>/<path>` from `tests/fixtures/pages/<host>/<path>`, adding `.html` when the last path segment has no extension, sets `Content-Type` from the extension, and answers 404 for anything missing. See `tests/fixtures/adapters/good/example-video.lua` for a complete example.

Do not commit credentials, cookies, private URLs or pages copied from a real site without permission. See [Contributing](../CONTRIBUTING.md).
