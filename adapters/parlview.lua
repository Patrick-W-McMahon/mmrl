-- ParlView videos (aph.gov.au/News_and_Events/Watch_Read_Listen/ParlView/video/<id>): the Australian Parliament's
-- HLS recordings and their details from its video API, as yt-dlp's ParlviewIE reads them.

local VALID = { [[https?://(?:www\.)?aph\.gov\.au/News_and_Events/Watch_Read_Listen/ParlView/video/(?P<id>[^/?#]+)]] }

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
  name = "Parlview",
  hosts = { "aph.gov.au", "www.aph.gov.au" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    local details = key(download_json("https://vodapi.aph.gov.au/api/search/parlview/" .. video_id, video_id),
      "videoDetails", video_id)
    local file = key(key(details, "files", video_id), "file", video_id)
    local media, subtitles = m3u8(key(file, "url", video_id), video_id)

    local info = { id = video_id, media = media, subtitles = subtitles }
    for _, k in ipairs({ "parlViewTitle", "title" }) do
      local t = str(get(details, k))
      if t then info.title = t break end
    end
    info.description = str(get(details, "parlViewDescription"))
    -- The length is written h:m:s:frames; the frames are dropped.
    local d = str(get(file, "duration"))
    local dm = d and mmrl.re_match([[(?P<duration>\d+:\d+:\d+):\d+$]], d)
    if dm then info.duration = nonnull(mmrl.parse_duration(dm.duration)) end
    local from = str(get(details, "recordingFrom"))
    if from then info.timestamp = nonnull(mmrl.parse_iso8601(from)) end
    local thumb = str(get(details, "thumbUrl"))
    if thumb then info.thumbnail = nonnull(mmrl.url_or_none(thumb)) end
    return info
  end,
}
