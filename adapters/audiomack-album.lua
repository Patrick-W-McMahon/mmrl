-- Audiomack albums (audiomack.com/album/...), as yt-dlp's AudiomackAlbumIE lists them: Audiomack's API
-- gives one song at a time, each with the album's id and title, until a song has no address.

local VALID = [[https?://(?:www\.)?audiomack\.com/(?:album/|(?=.+/album/))(?P<id>[\w/-]+)]]

local function val(x)
  if x == mmrl.null then return nil end
  return x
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

local function truthy(x)
  return x ~= nil and x ~= mmrl.null and x ~= false and x ~= "" and x ~= 0
    and not (type(x) == "table" and next(x) == nil)
end

return {
  name = "audiomack:album",
  key = "AudiomackAlbum",
  hosts = { "audiomack.com", "www.audiomack.com" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local tag = m.id:gsub("/album/", "/")
    local result = { type = "playlist", entries = {} }
    local track_no = 0
    while true do
      local api = string.format("http://www.audiomack.com/api/music/url/album/%s/%d?extended=1&_=%d", tag, track_no,
        math.floor(mmrl.time()))
      mmrl.report(tag .. ": Querying song information (" .. (track_no + 1) .. ")")
      local r = mmrl.fetch(api, { require_ok = true, note = "Unable to download JSON metadata", video_id = tag })
      local response = mmrl.parse_json(r.body, tag)
      if type(response) ~= "table" or response == mmrl.null then response = {} end

      if response.url == nil or response.error ~= nil then
        mmrl.fail("Invalid url for track " .. track_no .. " of album url " .. url, m.id, { expected = false })
      elseif not truthy(response.url) then
        break
      end
      if response.album_id ~= nil and result.id == nil then result.id = py_str(response.album_id) end
      if response.album_title ~= nil and result.title == nil then result.title = py_str(response.album_title) end
      local base = mmrl.url_basename(response.url)
      local song_id = base:match("^(.*)%.[^.]*$") or ""
      local id = response.id
      if id == nil then id = song_id end
      local title = response.title
      if title == nil then title = song_id end
      result.entries[#result.entries + 1] = {
        id = py_str(id),
        uploader = val(response.artist),
        title = val(title),
        single_format = true,
        media = { { url = response.url, kind = "video" } },
      }
      track_no = track_no + 1
    end
    return result
  end,
}
