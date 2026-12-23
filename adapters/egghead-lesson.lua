-- egghead.io lessons (egghead.io/lessons/<slug>): the lesson's HLS, DASH and plain media from egghead's API, as
-- yt-dlp's EggheadLessonIE reads them.

local VALID = { [[https?://(?:app\.)?egghead\.io/(?:api/v1/)?lessons/(?P<id>[^/?#&]+)]] }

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

-- EggheadBaseIE._call_api: egghead's v1 API, noted by what it reads.
local function call_api(path, id, resource, fatal)
  mmrl.report(id .. ": Downloading " .. resource .. " JSON")
  local r = mmrl.fetch("https://app.egghead.io/api/v1/" .. path,
    { require_ok = true, fatal = fatal, note = "Unable to download JSON metadata", video_id = id })
  if not r then return nil end
  return mmrl.parse_json(r.body, id)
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

local function manifest(kind, url, id)
  local note, errnote, parse, opts
  if kind == "hls" then
    note, errnote, parse, opts = "Downloading m3u8 information", "Failed to download m3u8 information", mmrl.m3u8_formats, { ext = "mp4", id = "hls" }
  else
    note, errnote, parse, opts = "Downloading MPD manifest", "Failed to download MPD manifest", mmrl.mpd_formats, { id = "dash" }
  end
  mmrl.report(id .. ": " .. note)
  local r = mmrl.fetch(url, { fatal = false, note = errnote, video_id = id })
  if not r then return {} end
  return parse(r.body, r.url, opts) or {}
end

return {
  name = "egghead:lesson",
  key = "EggheadLesson",
  hosts = { "egghead.io", "app.egghead.io" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local display_id = m.id
    local lesson = call_api("lessons/" .. display_id, display_id, "lesson")
    local lesson_id = py_str(key(lesson, "id", display_id))
    local title = key(lesson, "title", display_id)

    local media_urls = key(lesson, "media_urls", display_id)
    if not is_dict(media_urls) then
      mmrl.fail("'" .. type_name(media_urls) .. "' object has no attribute 'items'", nil, { bare = true })
    end
    local media = {}
    for _, k in ipairs(mmrl.keys(media_urls)) do
      local format_url = mmrl.url_or_none(nonnull(media_urls[k]))
      if format_url then
        local ext = mmrl.determine_ext(format_url)
        if ext == "m3u8" or ext == "mpd" then
          for _, f in ipairs(manifest(ext == "m3u8" and "hls" or "dash", format_url, lesson_id)) do media[#media + 1] = f end
        else
          media[#media + 1] = { kind = "video", url = format_url }
        end
      end
    end

    local tags = get(lesson, "tag_list")
    local series = get(lesson, "series")
    series = is_dict(series) and get(series, "title") or nil
    return {
      id = lesson_id,
      display_id = display_id,
      title = title,
      description = get(lesson, "summary"),
      thumbnail = get(lesson, "thumb_nail"),
      timestamp = nonnull(mmrl.unified_timestamp(get(lesson, "published_at"))),
      duration = nonnull(mmrl.int_or_none(get(lesson, "duration"))),
      view_count = nonnull(mmrl.int_or_none(get(lesson, "plays_count"))),
      tags = is_list(tags) and tags or nil,
      series = type(series) == "string" and series or nil,
      media = media,
    }
  end,
}
