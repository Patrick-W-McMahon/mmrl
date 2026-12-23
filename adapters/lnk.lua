-- LNK videos (lnk.lt/<show>/<id>): the video's HLS streams from LNK's player config, as yt-dlp's LnkIE reads them. A
-- stream the config marks as DRM-protected is left alone.

local VALID = { [[https?://(?:www\.)?lnk\.lt/[^/]+/(?P<id>\d+)]] }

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

return {
  name = "Lnk",
  hosts = { "lnk.lt", "www.lnk.lt" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    local config = download_json("https://lnk.lt/api/video/video-config/" .. video_id, video_id)
    local video = key(config, "videoInfo", video_id)
    local media, subtitles = {}, mmrl.ordered()
    if truthy(get(video, "videoUrl")) then
      local fmts, subs = m3u8(video.videoUrl, video_id, { no_ext = true })
      for _, f in ipairs(fmts) do media[#media + 1] = f end
      merge_subs(subtitles, subs)
    end
    if truthy(get(video, "videoFairplayUrl")) and not truthy(get(video, "drm")) then
      local fmts, subs = m3u8(video.videoFairplayUrl, video_id, { no_ext = true })
      for _, f in ipairs(fmts) do media[#media + 1] = f end
      merge_subs(subtitles, subs)
    end
    local poster = get(video, "posterImage")
    return {
      id = video_id,
      title = get(video, "title"),
      description = get(video, "description"),
      view_count = get(video, "viewsCount"),
      duration = get(video, "duration"),
      upload_date = nonnull(mmrl.unified_strdate(get(video, "airDate"))),
      thumbnail = (poster ~= nil and poster ~= "") and ("https://lnk.lt/all-images/" .. py_str(poster)) or "",
      episode_number = nonnull(mmrl.int_or_none(get(video, "episodeNumber"))),
      series = get(video, "programTitle"),
      media = media,
      subtitles = subtitles,
    }
  end,
}
