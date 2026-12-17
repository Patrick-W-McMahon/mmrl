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

The file returns a table with three fields:

```lua
return {
  -- Unique within the directory: lowercase letters, digits, "-", "_" and ".".
  name = "example-video",

  -- Lowercase host names. "*.example.com" matches every subdomain of
  -- example.com, but not example.com itself.
  hosts = { "video.example.com", "*.video.example.com" },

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

When several adapters list the same host, the first file in name order wins. A URL whose host no adapter lists gets `MMRL_ERR_UNSUPPORTED` for now; generic discovery comes in [milestone 2](roadmap.md).

## Result fields

| Field | Type | Notes |
| --- | --- | --- |
| `title` | string, optional | Valid UTF-8, at most 4096 bytes |
| `media` | list | One table per candidate. An empty or missing list means no media. |

Each media entry:

| Field | Type | Notes |
| --- | --- | --- |
| `kind` | string | `"video"`, `"audio"` or `"image"` |
| `url` | string | Absolute `http` or `https` URL. Use `mmrl.resolve_url` for relative links. |
| `format_id` | string, optional | Letters, digits, `-`, `_`, `.`, `+`. Must be unique within the result; MMRL assigns `video-1`, `video-2`, `audio-1` and so on when it is missing. |
| `ext` | string, optional | File extension without the dot, letters and digits only. MMRL lowercases it. |
| `mime_type` | string, optional | For example `video/mp4` |
| `width`, `height` | number, optional | Pixels |
| `bitrate_kbps` | number, optional | Kilobits per second |
| `protocol` | string, optional | `"http"` for a plain file, `"hls"` for an M3U8 playlist, `"dash"` for an MPD manifest. When it is missing, MMRL works it out from the extension and `mime_type`, and uses `"http"` otherwise. |

MMRL rejects a result that breaks these rules with `MMRL_ERR_INVALID_RESULT` and a message naming the field. Unknown fields are ignored, so adapters can carry fields that later versions will read.

## What adapters can use

Adapters get Lua's `string`, `table`, `math`, `utf8` and `coroutine` libraries and the safe base functions (`pairs`, `ipairs`, `pcall`, `error`, `tonumber`, `setmetatable` and so on). They do not get `io`, `os`, `package`, `require`, `debug`, `load`, `loadfile`, `dofile`, `print`, `collectgarbage` or `string.dump`, so an adapter cannot touch files, run programs, load native modules or load code from strings.

MMRL adds a global `mmrl` table:

| Function | Returns |
| --- | --- |
| `mmrl.fetch(url [, options])` | A response table (below). Raises an error if the request fails or a limit is reached. A non-2xx status is not an error unless you ask for `require_ok`; check `status`. |
| `mmrl.resolve_url(base, ref)` | `ref` resolved against `base` as a browser would, or `nil` if the result is not an http(s) URL. Removes `.` and `..` segments. |
| `mmrl.json_decode(text)` | The decoded value. Objects and arrays become tables, JSON `null` becomes `mmrl.null`, whole numbers become Lua integers when they fit. Raises an error on invalid JSON. |
| `mmrl.html_unescape(text)` | Text with `&amp;`, `&lt;`, `&gt;`, `&quot;`, `&apos;`, `&nbsp;` and numeric character references decoded. |
| `mmrl.null` | A value that stands for JSON `null`. |

Adapters never open network connections. `mmrl.fetch` checks the URL and the options, then asks the host's fetch callback, or the built-in transport, to make the request. URLs with credentials (`user:password@`) are refused, the fragment is never sent, and bytes outside printable ASCII are percent-encoded.

### Fetch options

| Option | Type | Meaning |
| --- | --- | --- |
| `method` | string | `"GET"` (the default), `"POST"` or `"HEAD"`. A `body` without a method means `"POST"`. |
| `headers` | table | Header name to value, for example `{ Referer = page.url, Range = "bytes=0-1023" }`. Headers that belong to the connection (`Host`, `Content-Length`, `Transfer-Encoding`, `Connection` and similar) are refused, and so are values with line breaks. |
| `body` | string | The POST body. Set `Content-Type` in `headers` to match. |
| `max_bytes` | integer | A smaller size limit for this response than the host's `max_response_bytes`. |
| `truncate` | boolean | Past the size limit, keep the first bytes and set `truncated` instead of failing. |
| `require_ok` | boolean | Fail with `MMRL_ERR_FETCH` ("HTTP 404 from ...") unless the status is 2xx. |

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

When no adapter lists a URL's host, MMRL runs its built-in generic adapter (`src/generic.lua`, compiled into the library). It recognizes a direct link to a media file, playlist or picture by its content type or extension, and on an HTML page it reads `<video>`, `<audio>` and `<source>` tags, Open Graph and Twitter card tags, and JSON-LD `VideoObject` and `AudioObject` data. A site that builds its player in script needs an adapter of its own. The name `generic` is reserved, and hosts can turn generic discovery off with `disable_generic`.

## Limits

Each adapter runs in its own Lua state. These limits are set by the host (see [Getting started](getting-started.md#limits)):

- Memory per adapter state.
- Lua VM instructions per call. Once the limit is reached, every further instruction raises an error, so wrapping a loop in `pcall` does not get around it.
- Fetches per discovery, and bytes per response.

Reaching any of them ends the call with `MMRL_ERR_LIMIT`. The limits protect the host from an adapter bug or an unexpectedly large page; they are not a reason to load adapters you do not trust.

## Testing an adapter

Each new adapter needs:

- A small synthetic or redistributable page fixture under `tests/fixtures/pages/<host>/`.
- An expected positive result and a no-match case in `tests/discover_test.c`.

The test fetch callback serves `https://<host>/<path>` from `tests/fixtures/pages/<host>/<path>`, adding `.html` when the last path segment has no extension, sets `Content-Type` from the extension, and answers 404 for anything missing. See `tests/fixtures/adapters/good/example-video.lua` for a complete example.

Do not commit credentials, cookies, private URLs or pages copied from a real site without permission. See [Contributing](../CONTRIBUTING.md).
