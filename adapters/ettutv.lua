-- ettu.tv table tennis videos (ettu.tv/.../playerpage/<id>): the stream ettu.tv's player settings point to, as
-- yt-dlp's EttuTvIE reads it.

local VALID = { [[https?://(?:www\.)?ettu\.tv/[^?#]+/playerpage/(?P<id>[0-9]+)]] }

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
  name = "EttuTv",
  hosts = { "ettu.tv", "www.ettu.tv" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    local settings = download_json("https://www.ettu.tv/api/v3/contents/" .. video_id
      .. "/player-settings?language=en&showTitle=true&device=desktop", video_id)
    local access = key(settings, "streamAccess", video_id)
    local stream = download_json(access, video_id, { method = "POST", body = "" })
    local media, subtitles = m3u8(key(key(stream, "data", video_id), "stream", video_id), video_id)

    local image, date, live = str(get(settings, "image")), get(settings, "date"), get(settings, "isLivestream")
    local info = {
      id = video_id,
      media = media,
      subtitles = subtitles,
      title = get(settings, "title"),
      description = get(get(settings, "metaInformation"), "competition"),
      thumbnail = image and nonnull(mmrl.url_or_none(image)) or nil,
      timestamp = type(date) == "string" and nonnull(mmrl.unified_timestamp(date)) or nil,
    }
    -- bool_or_none: only a real true or false.
    if type(live) == "boolean" then info.is_live = live end
    return info
  end,
}
