-- De Telegraaf videos (www.telegraaf.nl/video/<id>): the article's video id from the app's GraphQL API, then the
-- video's HLS, DASH and progressive files from TMG's playlist, as yt-dlp's TelegraafIE reads them.

local VALID = { [[https?://(?:www\.)?telegraaf\.nl/video/(?P<id>\d+)]] }

local function is_dict(x) return type(x) == "table" and x ~= mmrl.null and (next(x) == nil or #x == 0) end

local function nonnull(v) if v == mmrl.null then return nil end return v end

-- Python's obj[k] on JSON: a KeyError becomes yt-dlp's extractor error for `id`, or with no id the bare KeyError.
local function key(obj, k, id)
  if not is_dict(obj) or obj[k] == nil then
    if id == nil then mmrl.fail("'" .. k .. "'", nil, { bare = true }) end
    -- The link has no id group, so yt-dlp's error names no id (`id` false).
    mmrl.fail((id and (id .. ": ") or "") .. "An extractor error has occurred. (caused by KeyError('" .. k .. "'))", nil,
      { expected = false, bare = true })
  end
  return obj[k]
end

local function get(obj, k) if not is_dict(obj) then return nil end return nonnull(obj[k]) end

local function str(v) if type(v) == "string" then return v end return nil end

-- _download_json: the API's JSON, fatal.
local function download_json(url, id, opts)
  mmrl.report(id .. ": Downloading JSON metadata")
  local o = { require_ok = true, note = "Unable to download JSON metadata", video_id = id }
  for k, v in pairs(opts or {}) do o[k] = v end
  local body = mmrl.fetch(url, o).body
  return mmrl.parse_json(body, id)
end


local function py_str(v)
  if v == mmrl.null then return "None" end
  if v == true then return "True" end
  if v == false then return "False" end
  if math.type(v) == "integer" then return tostring(v) end
  if type(v) == "number" then return mmrl.str_or_none(v) end
  if type(v) == "table" then return nil end
  return tostring(v)
end

local function is_list(x) return type(x) == "table" and x ~= mmrl.null and (next(x) == nil or #x > 0) end

-- _extract_m3u8_formats_and_subtitles: the HLS playlist's formats and subtitles. `fatal` false keeps going without them.
local function m3u8(url, id, opts)
  opts = opts or {}
  mmrl.report(id .. ": Downloading m3u8 information")
  local r = mmrl.fetch(url, { require_ok = true, fatal = opts.fatal, note = "Failed to download m3u8 information", video_id = id })
  if not r then return {}, nil end
  local media, subs = mmrl.m3u8_formats(r.body, r.url, { ext = not opts.no_ext and "mp4" or nil, id = opts.id })
  return media or {}, subs
end

-- Python's `a or b` on JSON values.
local function truthy(v)
  if v == nil or v == mmrl.null or v == false or v == 0 or v == "" then return false end
  if type(v) == "table" and next(v) == nil then return false end
  return true
end

-- yt-dlp's parse_resolution.

-- _merge_subtitles: each language's tracks after the ones already there.
local function merge_subs(target, subs)
  for _, lang in ipairs(subs and mmrl.keys(subs) or {}) do
    local have = target[lang] or {}
    for _, t in ipairs(subs[lang]) do have[#have + 1] = t end
    target[lang] = have
  end
end

-- Python's obj[k] on JSON for a dict, a list (k a 0-based index) or None.
local function sub(obj, k, id)
  if obj == nil or obj == mmrl.null then mmrl.fail("'NoneType' object is not subscriptable", nil, { bare = true }) end
  if type(k) == "number" then
    if not is_list(obj) or obj[k + 1] == nil then mmrl.fail("list index out of range", nil, { bare = true }) end
    return obj[k + 1]
  end
  return key(obj, k, id)
end

-- A manifest with fatal=False: its formats, or none when it can't be downloaded.
local function manifest(kind, url, video_id)
  local note, errnote, parse, opts
  if kind == "hls" then
    note, errnote, parse, opts = "Downloading m3u8 information", "Failed to download m3u8 information", mmrl.m3u8_formats, { id = "hls", ext = "mp4" }
  else
    note, errnote, parse, opts = "Downloading MPD manifest", "Failed to download MPD manifest", mmrl.mpd_formats, { id = "dash" }
  end
  mmrl.report(video_id .. ": " .. note)
  local r = mmrl.fetch(url, { fatal = false, note = errnote, video_id = video_id })
  if not r then return {} end
  return (parse(r.body, r.url, opts)) or {}
end

return {
  name = "Telegraaf",
  hosts = { "telegraaf.nl", "www.telegraaf.nl" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local article_id = m.id
    local query = "{\n  article(uid: " .. article_id .. ") {\n    videos {\n      videoId\n    }\n  }\n}"
    local gql = download_json("https://app.telegraaf.nl/graphql?" .. mmrl.urllib.urlencode({ { "query", query } }), article_id,
      { headers = { ["User-Agent"] = "De Telegraaf/6.8.11 (Android 11; en_US)" } })
    local video_id = py_str(sub(sub(sub(sub(sub(gql, "data", article_id), "article", article_id), "videos", article_id), 0), "videoId", article_id))

    local playlist = download_json("https://content.tmgvideo.nl/playlist/item=" .. video_id .. "/playlist.json", video_id)
    local item = sub(sub(playlist, "items", article_id), 0)
    local title = sub(item, "title", article_id)

    local media = {}
    local locations = get(item, "locations")
    if not truthy(locations) then locations = {} end
    local adaptive = get(locations, "adaptive") or {}
    for _, location in ipairs(is_list(adaptive) and adaptive or {}) do
      local manifest_url = get(location, "src")
      if truthy(manifest_url) then
        local ext = mmrl.determine_ext(manifest_url)
        if ext == "m3u8" then
          for _, f in ipairs(manifest("hls", manifest_url, video_id)) do media[#media + 1] = f end
        elseif ext == "mpd" then
          for _, f in ipairs(manifest("dash", manifest_url, video_id)) do media[#media + 1] = f end
        else
          mmrl.warn("Unknown adaptive format " .. ext)
        end
      end
    end
    local progressive = get(locations, "progressive") or {}
    for _, location in ipairs(is_list(progressive) and progressive or {}) do
      local sources = get(location, "sources")
      local src = is_list(sources) and get(sources[1], "src") or nil
      if truthy(src) then
        local label = get(location, "label")
        media[#media + 1] = { kind = "video", url = src,
          width = nonnull(mmrl.int_or_none(get(location, "width"))), height = nonnull(mmrl.int_or_none(get(location, "height"))),
          format_id = "http" .. (truthy(label) and ("-" .. py_str(label)) or "") }
      end
    end

    return {
      id = video_id,
      title = title,
      description = get(item, "description"),
      media = media,
      duration = nonnull(mmrl.int_or_none(get(item, "duration"))),
      thumbnail = get(item, "poster"),
      timestamp = nonnull(mmrl.parse_iso8601(get(item, "datecreated"), " ")),
    }
  end,
}
