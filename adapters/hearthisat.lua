-- hearthis.at tracks (hearthis.at/<artist>/<track>): the stream and, when its file is a known media type, the
-- download from hearthis.at's API, as yt-dlp's HearThisAtIE reads them.

local VALID = { [[https?://(?:www\.)?hearthis\.at/(?P<artist>[^/?#]+)/(?P<title>[\w.-]+)]] }

-- yt-dlp's KNOWN_EXTENSIONS: its video, audio and manifest extensions.
local KNOWN = {}
for _, ext in ipairs({
  "3g2", "3gp", "f4v", "mk3d", "divx", "mpg", "ogv", "m4v", "wmv", "avi", "flv", "mkv", "mov", "mp4", "webm",
  "aiff", "aac", "ape", "asf", "f4a", "f4b", "m4b", "m4r", "oga", "ogx", "spx", "vorbis", "wma", "weba",
  "alac", "flac", "m4a", "mka", "mp3", "ogg", "opus", "wav", "f4f", "f4m", "m3u8", "smil", "mpd",
}) do KNOWN[ext] = true end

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

local function type_name(v)
  if v == nil or v == mmrl.null then return "NoneType" end
  if type(v) == "boolean" then return "bool" end
  if math.type(v) == "integer" then return "int" end
  if type(v) == "number" then return "float" end
  if type(v) == "string" then return "str" end
  if is_list(v) then return "list" end
  return "dict"
end

return {
  name = "HearThisAt",
  hosts = { "hearthis.at", "www.hearthis.at" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local display_id = m.artist .. " - " .. m.title
    local api_url = url:gsub("www%.", ""):gsub("hearthis%.at", "api-v2.hearthis.at")
    local data_json = download_json(api_url, display_id)
    local artist_json = get(data_json, "user")
    if not is_dict(artist_json) then
      mmrl.fail("'" .. type_name(artist_json) .. "' object has no attribute 'get'", nil, { bare = true })
    end
    local function s(v) if v == nil then return "None" end return py_str(v) end
    local title = s(get(artist_json, "username")) .. " - " .. s(get(data_json, "title"))
    local thumbnail = get(data_json, "artwork_url")
    if not truthy(thumbnail) then thumbnail = get(data_json, "thumb") end

    local media = {}
    local mp3_url = get(data_json, "stream_url")
    if truthy(mp3_url) then
      media[#media + 1] = { kind = "audio", format_id = "mp3", vcodec = "none", acodec = "mp3", url = mp3_url, ext = "mp3" }
    end
    if truthy(get(data_json, "download_url")) then
      local download_url = data_json.download_url
      local ext = mmrl.determine_ext(key(data_json, "download_filename", false))
      if KNOWN[ext] then
        media[#media + 1] = { kind = "audio", format_id = ext, vcodec = "none", ext = ext, url = download_url,
          acodec = ext, quality = 2 }
      end
    end

    return {
      id = get(data_json, "id"),
      display_id = display_id,
      title = title,
      media = media,
      thumbnail = thumbnail,
      description = get(data_json, "description"),
      duration = mmrl.str_to_int(get(data_json, "duration")),
      timestamp = get(data_json, "release_timestamp"),
      view_count = mmrl.str_to_int(get(data_json, "playback_count")),
      genre = get(data_json, "genre"),
    }
  end,
}
