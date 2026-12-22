-- Vocaroo (vocaroo.com, voca.ro): voice recordings, as yt-dlp's VocarooIE reads them. The MP3's address
-- follows from the id; a HEAD request checks it is there and gives its upload time.

local VALID = [[https?://(?:www\.)?(?:vocaroo\.com|voca\.ro)/(?:embed/)?(?P<id>\w+)]]

return {
  name = "Vocaroo",
  hosts = { "vocaroo.com", "www.vocaroo.com", "voca.ro", "www.voca.ro" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local audio_id = m.id
    local media_subdomain = "media"
    if #audio_id == 10 or (#audio_id == 12 and audio_id:sub(1, 1) == "1") then media_subdomain = "media1" end

    local mp3 = "https://" .. media_subdomain .. ".vocaroo.com/mp3/" .. audio_id
    local http_headers = { Referer = "https://vocaroo.com/" }
    mmrl.report(audio_id .. ": Downloading webpage")
    local r = mmrl.fetch(mp3, {
      method = "HEAD", headers = http_headers, require_ok = true, note = "Unable to download webpage", video_id = audio_id,
    })
    local stamp = r.headers and (r.headers["x-bz-upload-timestamp"] or r.headers["X-Bz-Upload-Timestamp"]) or nil
    return {
      id = audio_id,
      title = "",
      single_format = true,
      timestamp = mmrl.float_or_none(stamp, 1000),
      media = { { url = mp3, ext = "mp3", vcodec = "none", kind = "audio", http_headers = http_headers } },
    }
  end,
}
