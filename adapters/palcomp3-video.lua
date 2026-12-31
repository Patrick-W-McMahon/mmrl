-- Palco MP3 videos (palcomp3.com.br/<artist>/<song>/#clipe): the song's YouTube video, from the site's GraphQL API, as
-- yt-dlp's PalcoMP3VideoIE finds it. yt-dlp hands on the bare YouTube id; mmrl hands on its watch page.

local VALID = { [[https?://(?:www\.)?palcomp3\.com(?:\.br)?/(?P<artist>[^/]+)/(?P<id>[^/?&#]+)/?#clipe]] }

local GQL_QUERY_TMPL = '{\n  artist(slug: "%s") {\n    %s\n  }\n}'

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

return {
  name = "PalcoMP3:video",
  key = "PalcoMP3Video",
  hosts = { "palcomp3.com", "www.palcomp3.com", "palcomp3.com.br", "www.palcomp3.com.br" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local artist_slug, music_slug = m.artist, m.id
    local fields = 'music(slug: "' .. music_slug .. '") {\n      youtubeID\n    }'
    local music = key(key(call_api(artist_slug, fields, music_slug), "artist", music_slug), "music", music_slug)
    local youtube_id = py_str(nonnull(key(music, "youtubeID", music_slug)))
    return { type = "url", url = "https://www.youtube.com/watch?v=" .. youtube_id, ie = "Youtube", id = youtube_id }
  end,
}
