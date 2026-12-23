-- Culture Unplugged documentaries (cultureunplugged.com/documentary/watch-online/play/<id>/<name>): the film and its
-- details from the JSON the site keeps for each film, as yt-dlp's CultureUnpluggedIE reads them.

local VALID = { [[https?://(?:www\.)?cultureunplugged\.com/(?:documentary/watch-online/)?play/(?P<id>\d+)(?:/(?P<display_id>[^/#?]+))?]] }

local function is_dict(x) return type(x) == "table" and x ~= mmrl.null and (next(x) == nil or #x == 0) end

local function nonnull(v) if v == mmrl.null then return nil end return v end

-- Python's obj[k] on JSON: a KeyError becomes yt-dlp's extractor error for `id`, or with no id the bare KeyError.
local function key(obj, k, id)
  if not is_dict(obj) or obj[k] == nil then
    if id == nil then mmrl.fail("'" .. k .. "'", nil, { bare = true }) end
    mmrl.fail(id .. ": An extractor error has occurred. (caused by KeyError('" .. k .. "'))", nil,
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
  local media, subs = mmrl.m3u8_formats(r.body, r.url, { ext = "mp4", id = opts.id })
  return media or {}, subs
end

-- Python's `a or b` on JSON values.
local function truthy(v)
  if v == nil or v == mmrl.null or v == false or v == 0 or v == "" then return false end
  if type(v) == "table" and next(v) == nil then return false end
  return true
end

return {
  name = "CultureUnplugged",
  hosts = { "cultureunplugged.com", "www.cultureunplugged.com" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    local display_id = m.display_id or video_id
    local movie = download_json("http://www.cultureunplugged.com/movie-data/cu-" .. video_id .. ".json", display_id)
    local video_url = key(movie, "url", video_id)
    local title = key(movie, "title", video_id)

    local thumbnails = {}
    for preference, size in ipairs({ "small", "large" }) do
      local t = get(movie, size .. "_thumb")
      if truthy(t) then thumbnails[#thumbnails + 1] = { url = t, id = size, preference = preference - 1 } end
    end

    return {
      id = video_id,
      display_id = display_id,
      title = title,
      description = get(movie, "synopsis"),
      creator = get(movie, "producer"),
      duration = nonnull(mmrl.int_or_none(get(movie, "duration"))),
      view_count = nonnull(mmrl.int_or_none(get(movie, "views"))),
      thumbnails = thumbnails,
      single_format = true,
      media = { { url = video_url, kind = "video" } },
    }
  end,
}
