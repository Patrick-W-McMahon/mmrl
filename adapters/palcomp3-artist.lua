-- Palco MP3 artists (palcomp3.com.br/<artist>): every song the site's GraphQL API lists for the artist, as yt-dlp's
-- PalcoMP3ArtistIE reads them. A link to one of the artist's songs is the song's.

-- yt-dlp's suitable(): a link that the song pattern takes is the song's, so the lookahead leaves it out.
local VALID = { [[(?!https?://(?:www\.)?palcomp3\.com(?:\.br)?/[^/]+/[^/?&#])]]
  .. [[https?://(?:www\.)?palcomp3\.com(?:\.br)?/(?P<id>[^/?&#]+)]] }

local GQL_QUERY_TMPL = '{\n  artist(slug: "%s") {\n    %s\n  }\n}'
local MUSIC_FIELDS = "duration\n      hls\n      mp3File\n      musicID\n      plays\n      title"

local function nonnull(v) if v == mmrl.null then return nil end return v end

local function is_dict(x) return type(x) == "table" and x ~= mmrl.null and (next(x) == nil or #x == 0) end

local function is_list(x) return type(x) == "table" and x ~= mmrl.null and (next(x) == nil or #x > 0) end

-- Python's obj[k] on JSON: a KeyError becomes yt-dlp's extractor error for `id`.
local function key(obj, k, id)
  if not is_dict(obj) or obj[k] == nil then
    mmrl.fail(id .. ": An extractor error has occurred. (caused by KeyError('" .. k .. "'))", nil,
      { expected = false, bare = true })
  end
  return obj[k]
end

local function get(obj, k) if not is_dict(obj) then return nil end return nonnull(obj[k]) end

local function py_str(v)
  if v == nil or v == mmrl.null then return "None" end
  if v == true then return "True" end
  if v == false then return "False" end
  if math.type(v) == "integer" then return tostring(v) end
  if type(v) == "number" then return mmrl.str_or_none(v) end
  return tostring(v)
end

local function truthy(v)
  if v == nil or v == mmrl.null or v == false or v == 0 or v == "" then return false end
  if type(v) == "table" and next(v) == nil then return false end
  return true
end

-- _call_api: the GraphQL answer's data for the artist.
local function call_api(artist_slug, artist_fields, temp_id)
  local query = string.format(GQL_QUERY_TMPL, artist_slug, artist_fields)
  mmrl.report(artist_slug .. ": Downloading JSON metadata")
  local r = mmrl.fetch(mmrl.update_url_query("https://www.palcomp3.com.br/graphql/", { { "query", query } }),
    { require_ok = true, note = "Unable to download JSON metadata", video_id = artist_slug })
  return key(mmrl.parse_json(r.body, artist_slug), "data", temp_id or artist_slug)
end

-- _parse_music: the song's HLS playlist and MP3 file.
local function parse_music(music, id)
  local music_id = py_str(key(music, "musicID", id))
  local title = nonnull(key(music, "title", id))
  local media = {}
  local hls_url = get(music, "hls")
  if truthy(hls_url) then
    media[#media + 1] = { kind = "video", url = py_str(hls_url), protocol = "hls", ext = "mp4" }
  end
  local mp3_file = get(music, "mp3File")
  if truthy(mp3_file) then media[#media + 1] = { kind = "video", url = py_str(mp3_file) } end
  return {
    id = music_id,
    title = title ~= nil and py_str(title) or nil,
    media = media,
    duration = mmrl.int_or_none(get(music, "duration")),
    view_count = mmrl.int_or_none(get(music, "plays")),
  }
end

local ARTIST_FIELDS = "artistID\n    musics {\n      nodes {\n        " .. MUSIC_FIELDS .. "\n      }\n    }\n    name"

return {
  name = "PalcoMP3:artist",
  key = "PalcoMP3Artist",
  hosts = { "palcomp3.com", "www.palcomp3.com", "palcomp3.com.br", "www.palcomp3.com.br" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local artist_slug = m.id
    local artist = key(call_api(artist_slug, ARTIST_FIELDS), "artist", artist_slug)
    local nodes = get(get(artist, "musics"), "nodes")
    local entries = {}
    if is_list(nodes) then
      for _, music in ipairs(nodes) do entries[#entries + 1] = parse_music(music, artist_slug) end
    end
    local artist_id = get(artist, "artistID")
    local name = get(artist, "name")
    return {
      type = "playlist",
      id = artist_id ~= nil and mmrl.str_or_none(artist_id) or mmrl.null,
      title = name,
      entries = entries,
    }
  end,
}
