-- The "localsite" site for the mmrl command's run tests. It mirrors
-- tests/tools/ytdlp_plugins/yt_dlp_plugins/extractor/localsite.py, the
-- same site written as a yt-dlp extractor, so both programs see the same
-- videos and playlists. It fetches nothing but the /count/ page of the
-- upcoming videos; every other answer is built from the URL.

local BASE = "http://localhost:18765"

local function video(id)
  local n = 0
  for i = 1, #id do n = n + id:byte(i) end
  local media = {
    { kind = "video", url = BASE .. "/media/" .. id .. ".mp4", format_id = "sd", ext = "mp4",
      vcodec = "avc1.42001E", acodec = "mp4a.40.2", width = 640, height = 360, bitrate_kbps = 600 },
  }
  if id == "multi" then
    media[2] = { kind = "video", url = BASE .. "/media/multi-hd.webm", format_id = "hd", ext = "webm",
      vcodec = "vp9", acodec = "opus", width = 1280, height = 720, bitrate_kbps = 1500 }
  end
  if id == "half" then
    -- The better format is missing, for --check-formats.
    media[2] = { kind = "video", url = BASE .. "/media/none.mp4", format_id = "hd", ext = "mp4",
      vcodec = "avc1.64001F", acodec = "mp4a.40.2", width = 1280, height = 720, bitrate_kbps = 1500 }
  end
  if id == "broken" then media[1].url = BASE .. "/media/none.mp4" end
  if id == "hls" then
    -- Three segments: the first fails twice, the last always (tests/cli_run_test.cpp).
    media[1] = { kind = "video", url = BASE .. "/hls/play.m3u8", format_id = "hls", ext = "mp4", protocol = "hls",
      vcodec = "avc1.42001E", acodec = "mp4a.40.2", width = 640, height = 360, bitrate_kbps = 600 }
  end
  if id == "hlsn" then
    -- Five segments: the second fails once.
    media[1] = { kind = "video", url = BASE .. "/hls/n.m3u8", format_id = "hls", ext = "mp4", protocol = "hls",
      vcodec = "avc1.42001E", acodec = "mp4a.40.2", width = 640, height = 360, bitrate_kbps = 600 }
  end
  if id == "slow" then
    -- The first request of each run trickles (tests/cli_run_test.cpp), for --throttled-rate.
    media[1].url = BASE .. "/slow/bigslow.mp4"
  end
  if id == "hlsslow" then
    -- Two segments: the second trickles the first time.
    media[1] = { kind = "video", url = BASE .. "/hls/slow.m3u8", format_id = "hls", ext = "mp4", protocol = "hls",
      vcodec = "avc1.42001E", acodec = "mp4a.40.2", width = 640, height = 360, bitrate_kbps = 600 }
  end
  if id == "hlsdisc" then
    -- Three segments with a discontinuity after the first; only the part after it is the format.
    media[1] = { kind = "video", url = BASE .. "/hls/disc.m3u8", format_id = "hls", format_index = 1, ext = "mp4",
      protocol = "hls", vcodec = "avc1.42001E", acodec = "mp4a.40.2", width = 640, height = 360, bitrate_kbps = 600 }
  end
  if id == "flaky" or id == "down" then
    -- The server answers 503 to the first 2 requests for flaky and to every request for down.
    media[1].url = BASE .. "/flaky/" .. (id == "flaky" and 2 or 99) .. "/" .. id .. ".mp4"
  end
  local thumbnails, subtitles, http_headers
  if id == "hdr" then
    -- Request headers: the video's, and the hd format's own; the server checks them (tests/cli_run_test.cpp).
    media[1].url = BASE .. "/hdrmedia/sd.mp4"
    media[2] = { kind = "video", url = BASE .. "/hdrmedia/hd.mp4", format_id = "hd", ext = "mp4",
      vcodec = "avc1.64001F", acodec = "mp4a.40.2", width = 1280, height = 720, bitrate_kbps = 1500,
      http_headers = { Referer = BASE .. "/site/v/hdr", ["X-Format"] = "f1" } }
    http_headers = { ["X-Video"] = "v1" }
  end
  if id == "half" then
    thumbnails = {
      { url = BASE .. "/img/half.jpg", width = 120, height = 90 },
      { url = BASE .. "/img/none.mp4", id = "gone", width = 1280, height = 720 },
    }
  end
  if id == "rich" then
    -- Every column of the format, thumbnail and subtitle tables.
    media[2] = { kind = "video", url = BASE .. "/media/rich-hd.mp4", format_id = "hd", ext = "mp4",
      vcodec = "avc1.640028.a.b.c", acodec = "none", width = 1920, height = 1080, fps = 60, vbr_kbps = 2500,
      filesize = 123456789, dynamic_range = "HDR10", format_note = "Premium" }
    media[3] = { kind = "audio", url = BASE .. "/media/rich-aud.m4a", format_id = "aud", ext = "m4a",
      vcodec = "none", acodec = "mp4a.40.2", abr_kbps = 128, asr = 44100, audio_channels = 2, language = "en",
      format_note = "medium", container = "m4a_dash" }
    thumbnails = {
      { url = BASE .. "/img/rich-small.jpg", width = 120, height = 90 },
      { url = BASE .. "/img/rich-big.jpg", id = "big", width = 1280, height = 720 },
    }
    subtitles = {
      en = { { url = BASE .. "/subs/rich.en.vtt", name = "English" }, { url = BASE .. "/subs/rich.en.srt", name = "English" } },
      fr = { { url = BASE .. "/subs/rich.fr.vtt" } },
    }
  end
  return {
    thumbnails = thumbnails,
    subtitles = subtitles,
    http_headers = http_headers,
    id = id,
    title = "Video " .. id,
    uploader = "Local Uploader",
    upload_date = string.format("2023%02d%02d", n % 12 + 1, n % 28 + 1),
    duration = 30 + n % 600,
    view_count = n * 10,
    age_limit = id == "adult" and 18 or 0,
    media = media,
  }
end

local PLAYLISTS = {
  one = { "a", "b", "c" },
  two = { "d", "e", "multi", "f" },
  mixed = { "a", "broken", "c" },
}

local function entries(ids, from, to)
  local out = {}
  for i = from, to do
    local id = ids[i]
    out[#out + 1] = { type = "url", url = BASE .. "/site/v/" .. id, id = id, title = "Video " .. id }
  end
  return out
end

return {
  name = "localsite",
  hosts = { "localhost" },

  extract = function(url)
    local path = url:match("^http://localhost:18765(/.*)$")
    if not path then return nil end
    local id = path:match("^/site/v/([%w]+)$")
    if id == "soon" or id == "past" then
      -- Upcoming the first time in each run, for --wait-for-video.
      if mmrl.fetch(BASE .. "/count/" .. id).body == "1" then
        local info = { id = id, title = "Video " .. id, live_status = "is_upcoming", media = {} }
        if id == "past" then info.release_timestamp = 1600000000 end
        return info
      end
    end
    if id == "needhdr" then
      -- The server echoes some of the request's headers.
      local info = video(id)
      info.title = "Video needhdr " .. mmrl.fetch(BASE .. "/need").body
      return info
    end
    if id then return video(id) end
    local name = path:match("^/site/pl/([%w]+)$")
    local ids = name and PLAYLISTS[name]
    if ids then
      local result = { type = "playlist", id = "PL" .. name, title = "Playlist " .. name, uploader = "Local Uploader",
        entries = entries(ids, 1, #ids) }
      if name == "two" then
        -- Two pages, so the run reads the second one only when it needs it.
        result.entries = entries(ids, 1, 2)
        result.next_page = "two:3"
        result.playlist_count = #ids
      end
      return result
    end
    return nil
  end,

  page = function(token)
    local name, from = token:match("^(%w+):(%d+)$")
    local ids = PLAYLISTS[name]
    return { type = "playlist", entries = entries(ids, tonumber(from), #ids) }
  end,
}
