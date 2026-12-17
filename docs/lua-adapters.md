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
| `format_id` | string, optional | Letters, digits, `-`, `_`, `.`, `+`. Must be unique within the result; MMRL assigns `video-1`, `audio-2` and so on when it is missing. |
| `ext` | string, optional | File extension without the dot, letters and digits only. MMRL lowercases it. |
| `mime_type` | string, optional | For example `video/mp4` |
| `width`, `height` | number, optional | Pixels |
| `bitrate_kbps` | number, optional | Kilobits per second |

MMRL rejects a result that breaks these rules with `MMRL_ERR_INVALID_RESULT` and a message naming the field. Unknown fields are ignored, so adapters can carry fields that later versions will read.

## What adapters can use

Adapters get Lua's `string`, `table`, `math`, `utf8` and `coroutine` libraries and the safe base functions (`pairs`, `ipairs`, `pcall`, `error`, `tonumber`, `setmetatable` and so on). They do not get `io`, `os`, `package`, `require`, `debug`, `load`, `loadfile`, `dofile`, `print`, `collectgarbage` or `string.dump`, so an adapter cannot touch files, run programs, load native modules or load code from strings.

MMRL adds a global `mmrl` table:

| Function | Returns |
| --- | --- |
| `mmrl.fetch(url)` | A table with `status` (HTTP status), `body` (string) and `url` (final URL after redirects). Raises an error if the request fails or a limit is reached. A non-2xx status is not an error; check `status`. |
| `mmrl.resolve_url(base, ref)` | `ref` resolved against `base` as a browser would, or `nil` if the result is not an http(s) URL. Removes `.` and `..` segments. |
| `mmrl.json_decode(text)` | The decoded value. Objects and arrays become tables, JSON `null` becomes `mmrl.null`, whole numbers become Lua integers when they fit. Raises an error on invalid JSON. |
| `mmrl.html_unescape(text)` | Text with `&amp;`, `&lt;`, `&gt;`, `&quot;`, `&apos;`, `&nbsp;` and numeric character references decoded. |
| `mmrl.null` | A value that stands for JSON `null`. |

Adapters never open network connections. `mmrl.fetch` checks the URL and asks the host's fetch callback, or the built-in transport once it exists, to make the request. URLs with credentials (`user:password@`) are refused.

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

The test fetch callback serves `https://<host>/<path>` from `tests/fixtures/pages/<host>/<path>`, adding `.html` when the last path segment has no extension, and answers 404 for anything missing. See `tests/fixtures/adapters/good/example-video.lua` for a complete example.

Do not commit credentials, cookies, private URLs or pages copied from a real site without permission. See [Contributing](../CONTRIBUTING.md).
