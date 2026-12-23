-- BerufeTV films (web.arbeitsagentur.de/berufetv/.../film;filmId=<id>): the film's HLS and MP4 files and subtitles
-- from its video CDN, with the Federal Employment Agency's own details where its API has them, as yt-dlp's BerufeTVIE
-- reads them.

local VALID = { [[https?://(?:www\.)?web\.arbeitsagentur\.de/berufetv/[^?#]+/film;filmId=(?P<id>[\w-]+)]] }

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

-- The key yt-dlp sends to the agency's film API, as the BerufeTV page itself does.
local API_KEY = "79089773-4892-4386-86e6-e8503669f426"

return {
  name = "BerufeTV",
  hosts = { "web.arbeitsagentur.de", "www.web.arbeitsagentur.de" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id

    mmrl.report(video_id .. ": Downloading JSON metadata")
    local r = mmrl.fetch("https://rest.arbeitsagentur.de/infosysbub/berufetv/pc/v1/film-metadata", {
      headers = { ["X-API-Key"] = API_KEY }, require_ok = true, fatal = false, note = "Unable to download JSON metadata",
      video_id = video_id })
    local movie_metadata = r and mmrl.parse_json(r.body, video_id, { fatal = false }) or nil
    local meta = {}
    local list = get(movie_metadata, "metadaten")
    local items = {}
    if is_list(list) then items = list
    elseif is_dict(list) then for _, k in ipairs(mmrl.keys(list)) do items[#items + 1] = list[k] end end
    for _, i in ipairs(items) do
      if is_dict(i) and i.miId ~= nil and i.miId == video_id then meta = i break end
    end

    mmrl.report(video_id .. ": Downloading video JSON")
    local video = mmrl.parse_json(mmrl.fetch("https://d.video-cdn.net/play/player/8YRzUk6pTzmBdrsLe9Y88W/video/" .. video_id,
      { require_ok = true, note = "Unable to download JSON metadata", video_id = video_id }).body, video_id)
    local html = key(key(video, "videoSources", video_id), "html", video_id)
    local media, subtitles = {}, mmrl.ordered()
    for _, k in ipairs(mmrl.keys(html)) do
      local source = html[k]
      if not is_list(source) or source[1] == nil then mmrl.fail("list index out of range", nil, { bare = true }) end
      local first = source[1]
      if k == "auto" then
        local fmts, subs = m3u8(key(first, "source", video_id), video_id)
        for _, f in ipairs(fmts) do media[#media + 1] = f end
        subtitles = mmrl.ordered()
        for _, lang in ipairs(subs and mmrl.keys(subs) or {}) do subtitles[lang] = subs[lang] end
      else
        local src = key(first, "source", video_id)
        local mime = key(first, "mimeType", video_id)
        media[#media + 1] = { kind = "video", url = src, ext = nonnull(mmrl.mimetype2ext(nonnull(mime))), format_id = k }
      end
    end

    local tracks = get(video, "videoTracks")
    if truthy(tracks) and is_list(tracks) then
      for _, track in ipairs(tracks) do
        if get(track, "type") == "SUBTITLES" then
          local lang = key(track, "language", video_id)
          local entry = { url = key(track, "source", video_id), name = get(track, "label"), ext = "vtt" }
          local have = subtitles[lang] or {}
          have[#have + 1] = entry
          subtitles[lang] = have
        end
      end
    end

    local title = get(meta, "titel")
    if not truthy(title) then title = get(get(video, "videoMetaData"), "title") end
    local thumbnail = get(meta, "thumbnail")
    if not truthy(thumbnail) then
      thumbnail = "https://asset-out-cdn.video-cdn.net/private/videos/" .. video_id .. "/thumbnails/active"
    end
    local kategorie = get(meta, "kategorie")
    return {
      id = video_id,
      title = title,
      description = get(meta, "beschreibung"),
      thumbnail = thumbnail,
      duration = nonnull(mmrl.float_or_none(get(video, "duration"), 1000)),
      categories = truthy(kategorie) and { kategorie } or nil,
      tags = get(meta, "themengebiete"),
      subtitles = subtitles,
      media = media,
    }
  end,
}
