-- Bandcamp albums (artist.bandcamp.com/album/...), as yt-dlp's BandcampAlbumIE lists their tracks.

local VALID = [[https?://(?:(?P<subdomain>[^.]+)\.)?bandcamp\.com/album/(?P<id>[^/?#&]+)]]

local function truthy(v)
  if v == nil or v == mmrl.null or v == false or v == 0 or v == "" then return false end
  if type(v) == "table" then return next(v) ~= nil end
  return true
end

local function nn(v)
  if v == mmrl.null then return nil end
  return v
end

-- BandcampBaseIE._download_webpage, without the impersonated retry (see bandcamp.lua).
local function download_webpage(url, video_id)
  mmrl.report(video_id .. ": Downloading webpage")
  local page = mmrl.fetch(url, { require_ok = true, note = "Unable to download webpage", video_id = video_id })
  if mmrl.html_extract_title(page.body) == "Client Challenge" then
    mmrl.fail("The extractor is attempting impersonation, but no impersonate target is available. See  " ..
      "https://github.com/yt-dlp/yt-dlp#impersonation  for information on installing the required dependencies", video_id)
  end
  return page
end

local function data_attr(webpage, video_id, attr)
  local text = mmrl.html_search_regex("data-" .. attr .. [[=(["\'])({.+?})\1]], webpage, attr .. " data",
    { group = 2, video_id = video_id })
  local ok, value = pcall(mmrl.json_decode, text)
  if ok then return value end
  mmrl.fail("Failed to parse JSON", video_id, { expected = false })
end

return {
  name = "Bandcamp:album",
  key = "BandcampAlbum",
  hosts = { "bandcamp.com", "*.bandcamp.com" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local uploader_id, album_id = nn(m.subdomain), m.id
    local playlist_id = album_id or uploader_id
    local webpage = download_webpage(url, playlist_id).body
    local tralbum = data_attr(webpage, playlist_id, "tralbum")
    local track_info = tralbum.trackinfo
    if not truthy(track_info) then
      mmrl.fail("The page doesn't contain any tracks", playlist_id, { expected = false })
    end
    -- Only tracks with a duration can be played.
    local entries = {}
    for _, t in ipairs(track_info) do
      if truthy(t.duration) then
        entries[#entries + 1] = {
          type = "url",
          ie = "Bandcamp",
          url = mmrl.urljoin(url, t.title_link),
          id = mmrl.str_or_none(truthy(t.track_id) and t.track_id or nn(t.id)),
          title = nn(t.title),
        }
      end
    end

    local current = truthy(tralbum.current) and tralbum.current or {}
    return {
      type = "playlist",
      uploader_id = uploader_id,
      id = playlist_id,
      title = nn(current.title),
      description = nn(current.about),
      entries = entries,
    }
  end,
}
