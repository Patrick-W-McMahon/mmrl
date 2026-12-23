-- GodResource videos and streams (new.godresource.com/video/<id>): the stream's HLS or MP4 from GodResource's API, as
-- yt-dlp's GodResourceIE reads it.

local VALID = { [[https?://new\.godresource\.com/video/(?P<id>\w+)]] }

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
  name = "GodResource",
  hosts = { "new.godresource.com" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local display_id = m.id
    local api = download_json("https://api.godresource.com/api/Streams/" .. display_id, display_id)
    local video_url = key(api, "streamUrl", display_id)
    local is_live = get(api, "isLive")
    if not truthy(is_live) then is_live = false end

    local media, subtitles
    local ext = mmrl.determine_ext(video_url)
    if ext == "m3u8" then
      mmrl.report(display_id .. ": Downloading m3u8 information")
      local r = mmrl.fetch(video_url, { require_ok = true, note = "Failed to download m3u8 information", video_id = display_id })
      local f, s = mmrl.m3u8_formats(r.body, r.url, { live = is_live == true })
      media, subtitles = f or {}, s
    elseif ext == "mp4" then
      media, subtitles = { { url = video_url, ext = ext, kind = "video" } }, mmrl.ordered()
    else
      mmrl.fail("Unexpected video format " .. ext, display_id, { expected = false })
    end

    local thumb, views, channel_id = str(get(api, "thumbnail")), get(api, "views"), get(api, "channelId")
    local created, modified = str(get(api, "streamDateCreated")), str(get(api, "streamDataModified"))
    return {
      id = display_id,
      media = media,
      subtitles = subtitles,
      title = str(get(api, "title")) or "",
      is_live = is_live,
      thumbnail = thumb and nonnull(mmrl.url_or_none(thumb)) or nil,
      view_count = math.type(views) == "integer" and views or nil,
      channel = str(get(api, "channelName")),
      channel_id = channel_id ~= nil and nonnull(mmrl.str_or_none(channel_id)) or nil,
      timestamp = created and nonnull(mmrl.unified_timestamp(created)) or nil,
      modified_timestamp = modified and nonnull(mmrl.unified_timestamp(modified)) or nil,
    }
  end,
}
