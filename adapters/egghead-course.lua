-- egghead.io courses and playlists (egghead.io/courses/<slug>): the course's lessons as a playlist of egghead
-- lessons, as yt-dlp's EggheadCourseIE reads them.

local VALID = { [[https?://(?:app\.)?egghead\.io/(?:course|playlist)s/(?P<id>[^/?#&]+)]] }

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

return {
  name = "egghead:course",
  key = "EggheadCourse",
  hosts = { "egghead.io", "app.egghead.io" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local playlist_id = m.id
    local series_path = "series/" .. playlist_id
    local lessons = call_api(series_path .. "/lessons", playlist_id, "course lessons")
    local entries = {}
    for _, lesson in ipairs(is_list(lessons) and lessons or {}) do
      local lesson_url = mmrl.url_or_none(get(lesson, "http_url"))
      if lesson_url then
        local lesson_id = get(lesson, "id")
        local e = { type = "url", url = lesson_url, ie = "EggheadLesson" }
        if truthy(lesson_id) then e.id = py_str(lesson_id) end
        entries[#entries + 1] = e
      end
    end
    local course = call_api(series_path, playlist_id, "course", false)
    if not is_dict(course) then course = {} end
    local id = get(course, "id")
    return {
      type = "playlist",
      id = truthy(id) and py_str(id) or nil,
      title = get(course, "title"),
      description = get(course, "description"),
      entries = entries,
    }
  end,
}
