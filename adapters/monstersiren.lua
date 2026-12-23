-- Monster Siren songs (monster-siren.hypergryph.com/music/<id>): the song, its lyrics and its album from Monster
-- Siren's API, as yt-dlp's MonsterSirenHypergryphMusicIE reads them.

local VALID = { [[https?://monster-siren\.hypergryph\.com/music/(?P<id>\d+)]] }
local API = "https://monster-siren.hypergryph.com/api"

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
  name = "monstersiren",
  key = "MonsterSirenHypergryphMusic",
  hosts = { "monster-siren.hypergryph.com" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local audio_id = m.id
    local song = download_json(API .. "/song/" .. audio_id, audio_id)
    if get(song, "code") ~= 0 or math.type(song.code) == nil then
      local msg = str(get(song, "msg"))
      if msg and msg ~= "" then mmrl.fail(msg, audio_id) end
      mmrl.fail("API returned an error response", audio_id, { expected = false })
    end
    local data = get(song, "data")

    local album
    local album_id = str(get(data, "albumCid"))
    if album_id and album_id ~= "" then
      mmrl.report(album_id .. ": Downloading JSON metadata")
      local r = mmrl.fetch(API .. "/album/" .. album_id .. "/detail",
        { require_ok = true, fatal = false, note = "Unable to download JSON metadata", video_id = album_id })
      album = r and mmrl.parse_json(r.body, album_id, { fatal = false })
    end

    local info = { id = audio_id, single_format = true }
    local media = { kind = "audio", vcodec = "none" }
    if is_dict(data) then
      info.title = str(get(data, "name"))
      local artists = get(data, "artists")
      if is_list(artists) then
        info.artists = {}
        for _, a in ipairs(artists) do if type(a) == "string" then info.artists[#info.artists + 1] = a end end
      end
      local lyric = get(data, "lyricUrl")
      if type(lyric) == "string" and lyric ~= "" then
        info.subtitles = mmrl.ordered()
        info.subtitles.en = { { url = lyric } }
      end
      local source = str(get(data, "sourceUrl"))
      media.url = source and nonnull(mmrl.url_or_none(source)) or nil
    end
    info.media = { media }
    local ad = get(album, "data")
    if is_dict(ad) then
      info.album = str(get(ad, "name"))
      local intro = str(get(ad, "intro"))
      if intro then info.description = nonnull(mmrl.clean_html(intro)) end
      local cover = str(get(ad, "coverUrl"))
      info.thumbnail = cover and nonnull(mmrl.url_or_none(cover)) or nil
    end
    return info
  end,
}
