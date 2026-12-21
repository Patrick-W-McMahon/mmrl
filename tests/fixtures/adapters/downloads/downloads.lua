-- Test adapter for downloading. Each path picks a case; the test's fetch
-- callback serves the media from tests/fixtures/downloads.
local ISM = [[<?xml version="1.0"?>
<SmoothStreamingMedia MajorVersion="2" MinorVersion="0" TimeScale="10000000" Duration="40000000">
 <StreamIndex Type="video" Name="video" Chunks="2" QualityLevels="1" Url="QualityLevels({bitrate})/Fragments(video={start time})">
  <QualityLevel Index="0" Bitrate="1000000" FourCC="H264" MaxWidth="1280" MaxHeight="720" CodecPrivateData="000000016742E01E0000000168CE3880"/>
  <c t="0" d="20000000"/>
  <c d="20000000"/>
 </StreamIndex>
</SmoothStreamingMedia>]]

local function one(url, extra)
  local m = { kind = "video", url = url, ext = "mp4", vcodec = "avc1.64001f", acodec = "mp4a.40.2", height = 360 }
  for k, v in pairs(extra or {}) do m[k] = v end
  return { m }
end

return {
  name = "downloads",
  hosts = { "dl.example" },
  extract = function(url)
    local case = url:match("^https://dl%.example/watch/(.*)$")
    if case == nil then return nil end
    local base = { id = case, title = "Clip " .. case }
    if case == "http" or case == "flaky" or case == "cut" or case == "norange" or case == "missing" or case == "empty" or case == "off" or case == "badcomment" then
      base.media = one("https://dl.example/files/" .. case .. ".bin")
    elseif case == "checkfmt" then
      base.media = {
        { kind = "video", url = "https://dl.example/files/missing.bin", ext = "mp4", vcodec = "avc1.64001f", acodec = "mp4a.40.2", height = 720 },
        { kind = "video", url = "https://dl.example/files/http.bin", ext = "mp4", vcodec = "avc1.64001f", acodec = "mp4a.40.2", height = 360 },
      }
    elseif case == "merge" then
      base.media = {
        { kind = "video", url = "https://dl.example/files/video.bin", ext = "mp4", vcodec = "avc1.64001f", acodec = "none", height = 720 },
        { kind = "audio", url = "https://dl.example/files/audio.bin", ext = "m4a", vcodec = "none", acodec = "mp4a.40.2", abr_kbps = 128 },
      }
    elseif case == "realmerge" then
      base.media = {
        { kind = "video", url = "https://dl.example/files/real-video.mp4", ext = "mp4", vcodec = "mp4v.20.8", acodec = "none", height = 120 },
        { kind = "audio", url = "https://dl.example/files/real-audio.m4a", ext = "m4a", vcodec = "none", acodec = "mp4a.40.2", abr_kbps = 64 },
      }
    elseif case == "realav" then
      base.media = one("https://dl.example/files/real-av.mp4", { vcodec = "mp4v.20.8", height = 120 })
    elseif case == "realembed" then
      base.media = one("https://dl.example/files/real-av.mp4", { vcodec = "mp4v.20.8", height = 120 })
      base.thumbnails = { { url = "https://dl.example/files/real-thumb.png" } }
      base.subtitles = { en = { { url = "https://dl.example/files/sub.en.srt", ext = "srt" } } }
    elseif case == "realchapters" then
      base.media = one("https://dl.example/files/real-long.mp4", { vcodec = "mp4v.20.8", height = 120 })
      base.duration = 4
      base.chapters = { { start_time = 0, end_time = 1, title = "Intro" }, { start_time = 1, end_time = 3, title = "Main" },
                        { start_time = 3, end_time = 4, title = "Outro" } }
    elseif case == "section" then
      -- A clip of a longer video, as yt-dlp's YouTube clips are: downloaded with ffmpeg.
      base.media = one("https://dl.example/files/http.bin")
      base.section_start = 2
      base.section_end = 4.5
    elseif case == "section-dash" then
      base.media = one("https://dl.example/dash/manifest.mpd", {
        protocol = "dash", fragment_base_url = "https://dl.example/dash/", fragments = { { path = "init.mp4" } } })
      base.section_start = 1
    elseif case == "hls" or case == "sample-aes" or case == "live-hls" then
      local name = case == "sample-aes" and "sample-aes.m3u8" or "media.m3u8"
      base.media = one("https://dl.example/hls/" .. name, { protocol = "hls", ext = "mp4" })
      if case == "live-hls" then base.live_status = "is_live" end
    elseif case == "dash" then
      base.media = one("https://dl.example/dash/manifest.mpd", {
        protocol = "dash", fragment_base_url = "https://dl.example/dash/",
        fragments = { { path = "init.mp4" }, { path = "1.m4s", duration = 2 }, { path = "2.m4s", duration = 2 },
                      { url = "https://dl.example/dash/3.m4s", duration = 2 } } })
    elseif case == "dash-gap" then
      base.media = one("https://dl.example/dash/manifest.mpd", {
        protocol = "dash", fragment_base_url = "https://dl.example/dash/",
        fragments = { { path = "init.mp4" }, { path = "gone.m4s" }, { path = "2.m4s" } } })
    elseif case == "mhtml" then
      -- A storyboard, as yt-dlp's Twitch and YouTube list them: images of thumbnails in one MHTML file.
      base.media = { { kind = "image", url = "https://dl.example/mhtml/0.jpg", format_id = "sb0", ext = "mhtml",
        protocol = "mhtml", vcodec = "none", acodec = "none", width = 160, height = 90, rows = 5, columns = 5,
        fragments = { { url = "https://dl.example/mhtml/0.jpg", duration = 2.5 }, { url = "https://dl.example/mhtml/1.png", duration = 1.5 },
                      { url = "https://dl.example/mhtml/gone.jpg", duration = 1.0 } } } }
    elseif case == "ism" or case == "section-ism" then
      local media = mmrl.ism_formats(ISM, "https://dl.example/ism/v.ism/Manifest", { id = "mss" })
      base.media = media
      if case == "section-ism" then base.section_start = 1 end
    else
      return nil
    end
    return base
  end,
  -- Asked only for --write-comments. nil turns comments off for that video.
  comments = function(url, id)
    if id == "off" then return nil end
    if id == "badcomment" then return { { author = "No text" } } end
    return {
      { id = "c1", parent = "root", text = "First!", author = "Ann", timestamp = 1700000000, like_count = 3, is_pinned = true },
      { id = "c2", parent = "c1", html = "<b>Reply</b> to " .. url, author_is_uploader = false },
    }
  end,
}
