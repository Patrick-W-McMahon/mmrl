-- Digiteka / Ultimedia players (www.ultimedia.com/deliver/... and /default/index/video.../id/<id>): the video's HLS
-- stream and MP4 files from the player configuration, as yt-dlp's DigitekaIE reads it.

local VALID = { [[https?://(?:www\.)?(?:digiteka\.net|ultimedia\.com)/(?:deliver/(?P<embed_type>generic|musique)(?:/[^/]+)*/(?:src|article)|default/index/video(?P<site_type>generic|music)/id)/(?P<id>[\d+a-z]+)]] }

-- The one player id that yt-dlp uses for every Ultimedia video.
local IFRAME_MD_ID = "01836272"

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

return {
  name = "Digiteka",
  hosts = { "digiteka.net", "www.digiteka.net", "ultimedia.com", "www.ultimedia.com" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    mmrl.report(video_id .. ": Downloading player configuration")
    local conf = mmrl.parse_json(mmrl.fetch("https://www.ultimedia.com/player/getConf/" .. IFRAME_MD_ID .. "/1/" .. video_id,
      { require_ok = true, note = "Unable to download JSON metadata", video_id = video_id }).body, video_id)
    local video_info = key(conf, "video", video_id)

    local media, subtitles = {}, mmrl.ordered()
    local sources = get(video_info, "media_sources")
    local hls_url = nonnull(mmrl.url_or_none(get(get(sources, "hls"), "hls_auto")))
    if hls_url then
      local fmts, subs = m3u8(hls_url, video_id, { fatal = false, id = "hls" })
      for _, f in ipairs(fmts) do media[#media + 1] = f end
      merge_subs(subtitles, subs)
    end
    local mp4 = get(sources, "mp4")
    for _, format_id in ipairs(is_dict(mp4) and mmrl.keys(mp4) or {}) do
      local mp4_url = nonnull(mp4[format_id])
      if truthy(mp4_url) then
        local tail = format_id:match("^[^_]*_(.*)$") or ""
        media[#media + 1] = { kind = "video", url = mp4_url, format_id = format_id, ext = "mp4",
          height = nonnull(mmrl.int_or_none(tail)) }
      end
    end

    return {
      id = video_id,
      media = media,
      subtitles = subtitles,
      title = str(get(video_info, "title")),
      thumbnail = nonnull(mmrl.url_or_none(get(video_info, "image"))),
      duration = nonnull(mmrl.int_or_none(get(video_info, "duration"))),
      timestamp = nonnull(mmrl.int_or_none(get(video_info, "creationDate"))),
      uploader_id = str(get(video_info, "ownerId")),
    }
  end,
}
