-- ReverbNation (reverbnation.com/<artist>/song/<id>-<name>): songs from ReverbNation's API, as yt-dlp's
-- ReverbNationIE reads them.

local VALID = [[https?://(?:www\.)?reverbnation\.com/.*?/song/(?P<id>\d+).*?$]]

local function truthy(x)
  return x ~= nil and x ~= mmrl.null and x ~= false and x ~= "" and x ~= 0
    and not (type(x) == "table" and next(x) == nil)
end

return {
  name = "ReverbNation",
  hosts = { "reverbnation.com", "www.reverbnation.com" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local song_id = m.id

    local note = "Downloading information of song " .. song_id
    mmrl.report(song_id .. ": " .. note)
    local r = mmrl.fetch("https://api.reverbnation.com/song/" .. song_id,
      { require_ok = true, note = "Unable to download JSON metadata", video_id = song_id })
    local api = mmrl.parse_json(r.body, song_id)
    if type(api) ~= "table" or api == mmrl.null then api = {} end

    local function key(k)
      local v = api[k]
      if v == nil then
        mmrl.fail(song_id .. ": An extractor error has occurred. (caused by KeyError('" .. k .. "'))", nil,
          { expected = false, bare = true })
      end
      return v
    end

    local THUMBNAILS = { "thumbnail", "image" }
    local quality = mmrl.qualities(THUMBNAILS)
    local thumbnails = {}
    for _, thumb_key in ipairs(THUMBNAILS) do
      if truthy(api[thumb_key]) then
        thumbnails[#thumbnails + 1] = { url = api[thumb_key], preference = quality(thumb_key) }
      end
    end

    local title = key("name")
    local media_url = key("url")
    local artist = api.artist
    if type(artist) ~= "table" or artist == mmrl.null then artist = {} end
    local uploader = artist.name
    if uploader == mmrl.null then uploader = nil end

    return {
      id = song_id,
      title = title ~= mmrl.null and title or nil,
      uploader = uploader,
      uploader_id = mmrl.str_or_none(artist.id),
      thumbnails = thumbnails,
      single_format = true,
      media = { { url = media_url, ext = "mp3", vcodec = "none", kind = "audio" } },
    }
  end,
}
