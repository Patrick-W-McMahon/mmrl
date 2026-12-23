-- CrowdBunker videos (crowdbunker.com/v/<id>): the video's DASH and HLS streams, captions and details from the
-- divulg.org API, as yt-dlp's CrowdBunkerIE reads them.

local VALID = { [[https?://(?:www\.)?crowdbunker\.com/v/(?P<id>[^/?#$&]+)]] }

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

-- A manifest with fatal=False: its formats and subtitles, or none when it can't be downloaded.
local function manifest(kind, url, video_id)
  local note, errnote, parse, opts
  if kind == "hls" then
    note, errnote, parse, opts = "Downloading m3u8 information", "Failed to download m3u8 information", mmrl.m3u8_formats, { id = "hls" }
  else
    note, errnote, parse, opts = "Downloading MPD manifest", "Failed to download MPD manifest", mmrl.mpd_formats, { id = "dash" }
  end
  mmrl.report(video_id .. ": " .. note)
  local r = mmrl.fetch(url, { fatal = false, note = errnote, video_id = video_id })
  if not r then return {}, nil end
  local f, s = parse(r.body, r.url, opts)
  return f or {}, s
end

return {
  name = "CrowdBunker",
  hosts = { "crowdbunker.com", "www.crowdbunker.com" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    local data_json = download_json("https://api.divulg.org/post/" .. video_id .. "/details", video_id,
      { headers = { accept = "application/json, text/plain, */*" } })
    local video_json = key(data_json, "video", video_id)

    local media, subtitles = {}, mmrl.ordered()
    local captions = get(video_json, "captions")
    for _, c in ipairs(is_list(captions) and captions or {}) do
      local sub_url = get(get(c, "file"), "url")
      if truthy(sub_url) then
        local lang = is_dict(c) and c.languageCode
        if lang == nil then lang = "fr" end
        lang = py_str(nonnull(lang))
        local list = subtitles[lang] or {}
        list[#list + 1] = { url = sub_url }
        subtitles[lang] = list
      end
    end

    local mpd_url = nonnull(mmrl.url_or_none(get(get(video_json, "dashManifest"), "url")))
    if mpd_url then
      local f, s = manifest("dash", mpd_url, video_id)
      for _, x in ipairs(f) do media[#media + 1] = x end
      merge_subs(subtitles, s)
    end
    local m3u8_url = nonnull(mmrl.url_or_none(get(get(video_json, "hlsManifest"), "url")))
    if m3u8_url then
      local f, s = manifest("hls", m3u8_url, video_id)
      for _, x in ipairs(f) do media[#media + 1] = x end
      merge_subs(subtitles, s)
    end

    local thumbnails = {}
    local images = get(video_json, "thumbnails")
    for _, image in ipairs(is_list(images) and images or {}) do
      if truthy(get(image, "url")) then
        thumbnails[#thumbnails + 1] = { url = image.url,
          height = nonnull(mmrl.int_or_none(get(image, "height"))), width = nonnull(mmrl.int_or_none(get(image, "width"))) }
      end
    end

    local channel = get(data_json, "channel")
    local published = get(video_json, "publishedAt")
    if not truthy(published) then published = get(video_json, "createdAt") end
    return {
      id = video_id,
      title = get(video_json, "title"),
      description = get(video_json, "description"),
      view_count = get(video_json, "viewCount"),
      duration = get(video_json, "duration"),
      uploader = get(channel, "name"),
      uploader_id = get(channel, "id"),
      like_count = get(data_json, "likesCount"),
      upload_date = nonnull(mmrl.unified_strdate(published)),
      thumbnails = thumbnails,
      media = media,
      subtitles = subtitles,
    }
  end,
}
