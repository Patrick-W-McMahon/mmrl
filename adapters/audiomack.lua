-- Audiomack (audiomack.com/song/...): songs from Audiomack's API, as yt-dlp's AudiomackIE reads them.
-- A song that only wraps a SoundCloud track goes to the SoundCloud adapter.

local VALID = [[https?://(?:www\.)?audiomack\.com/(?:song/|(?=.+/song/))(?P<id>[\w/-]+)]]
-- yt-dlp's SoundcloudIE._VALID_URL, as soundcloud.lua has it; keep the two the same.
local SOUNDCLOUD = [=[^(?:https?://)?(?:(?:(?:www\.|m\.)?soundcloud\.com/(?!stations/track)(?P<uploader>[\w\d-]+)/(?!(?:tracks|albums|sets(?:/.+?)?|reposts|likes|spotlight|comments)/?(?:$|[?#]))(?P<title>[\w\d-]+)(?:/(?P<token>(?!(?:albums|sets|recommended))[^?]+?))?(?:[?].*)?$)|(?:api(?:-v2)?\.soundcloud\.com/tracks/(?:soundcloud%3Atracks%3A)?(?P<track_id>\d+)(?:/?\?secret_token=(?P<secret_token>[^&]+))?))]=]

local function val(x)
  if x == mmrl.null then return nil end
  return x
end

-- Python's truth test of a JSON value.
local function truthy(x)
  return x ~= nil and x ~= mmrl.null and x ~= false and x ~= "" and x ~= 0
    and not (type(x) == "table" and next(x) == nil)
end

-- Python's str() of a JSON number or string.
local function py_str(x)
  if x == nil or x == mmrl.null then return "None" end
  if type(x) == "number" then
    if math.type(x) == "integer" then return tostring(x) end
    if x == math.floor(x) and x > -1e16 and x < 1e16 then return string.format("%.1f", x) end
    return tostring(x)
  end
  if x == true then return "True" end
  if x == false then return "False" end
  return tostring(x)
end

return {
  name = "audiomack",
  key = "Audiomack",
  hosts = { "audiomack.com", "www.audiomack.com" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local tag = m.id:gsub("/song/", "/")

    local api = string.format("http://www.audiomack.com/api/music/url/song/%s?extended=1&_=%d", tag,
      math.floor(mmrl.time()))
    mmrl.report(tag .. ": Downloading JSON metadata")
    local r = mmrl.fetch(api, { require_ok = true, note = "Unable to download JSON metadata", video_id = tag })
    local response = mmrl.parse_json(r.body, tag)
    if type(response) ~= "table" or response == mmrl.null then response = {} end

    if not truthy(response.url) or response.error ~= nil then
      mmrl.fail("Invalid url " .. url, m.id, { expected = false })
    end

    if type(response.url) == "string" and mmrl.re_match(SOUNDCLOUD, response.url) then
      return { type = "url", url = response.url, ie = "Soundcloud" }
    end

    local id = response.id
    if id == nil then id = tag end
    return {
      id = py_str(id),
      uploader = val(response.artist),
      title = val(response.title),
      single_format = true,
      media = { { url = response.url, kind = "video" } },
    }
  end,
}
