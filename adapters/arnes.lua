-- Arnes Video (video.arnes.si/watch/<id>): the video's files and details from Arnes' public video API, as yt-dlp's
-- ArnesIE reads them.

local VALID = { [[https?://video\.arnes\.si/(?:[a-z]{2}/)?(?:watch|embed|api/(?:asset|public/video))/(?P<id>[0-9a-zA-Z]{12})]] }
local BASE = "https://video.arnes.si"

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
-- Python's `a or b` on JSON values.
local function truthy(v)
  if v == nil or v == mmrl.null or v == false or v == 0 or v == "" then return false end
  if type(v) == "table" and next(v) == nil then return false end
  return true
end

-- yt-dlp's parse_resolution.

-- Python's str + x, for x that is not a string.
local function concat_error(v)
  local t = v == nil and "NoneType" or (v == mmrl.null and "NoneType") or (type(v) == "boolean" and "bool")
    or (math.type(v) == "integer" and "int") or (type(v) == "number" and "float") or (is_list(v) and "list") or "dict"
  return 'can only concatenate str (not "' .. t .. '") to str'
end

return {
  name = "video.arnes.si",
  key = "Arnes",
  hosts = { "video.arnes.si" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    local video = key(download_json(BASE .. "/api/public/video/" .. video_id, video_id), "data", video_id)
    local title = key(video, "title", video_id)

    local media = {}
    local list = get(video, "media")
    if truthy(list) and is_list(list) then
      for _, item in ipairs(list) do
        local media_url = get(item, "url")
        if truthy(media_url) then
          local fmt = get(item, "format")
          if type(fmt) == "string" and fmt:sub(1, 7) == "FORMAT_" then fmt = fmt:sub(8) end
          media[#media + 1] = { kind = "video", url = BASE .. media_url, format_id = fmt,
            format_note = get(item, "formatTranslation"), width = nonnull(mmrl.int_or_none(get(item, "width"))),
            height = nonnull(mmrl.int_or_none(get(item, "height"))) }
        end
      end
    end

    local channel = get(video, "channel")
    if not truthy(channel) then channel = {} end
    local channel_id = get(channel, "url")
    local thumbnail = get(video, "thumbnailUrl")
    if type(thumbnail) ~= "string" then
      -- yt-dlp passes a TypeError on as it is.
      mmrl.fail(concat_error(thumbnail), nil, { bare = true })
    end
    local t = mmrl.parse_qs(url)
    t = t and t.t
    return {
      id = video_id,
      title = title,
      media = media,
      thumbnail = BASE .. thumbnail,
      description = get(video, "description"),
      license = get(video, "license"),
      creator = get(video, "author"),
      timestamp = nonnull(mmrl.parse_iso8601(get(video, "creationTime"))),
      channel = get(channel, "name"),
      channel_id = channel_id,
      channel_url = (channel_id ~= nil and channel_id ~= "") and (BASE .. "/?channel=" .. py_str(channel_id)) or "",
      duration = nonnull(mmrl.float_or_none(get(video, "duration"), 1000)),
      view_count = nonnull(mmrl.int_or_none(get(video, "views"))),
      tags = get(video, "hashtags"),
      start_time = type(t) == "table" and nonnull(mmrl.int_or_none(t[1])) or nil,
    }
  end,
}
