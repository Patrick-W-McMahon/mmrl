-- Synthetic catalog.example site for MMRL's tests: rich metadata,
-- playlists with pages, search, and "url" results that point elsewhere.
-- It fetches nothing; every answer is built from the URL.

local BASE = "https://catalog.example"
local SEARCH_TOTAL = 10
local SEARCH_PAGE = 4

local function video(id)
  return {
    id = id,
    title = "Catalog video " .. id,
    description = "Line one.\nLine two.",
    uploader = "Catalog Channel",
    uploader_id = "catalog",
    uploader_url = BASE .. "/u/catalog",
    channel = "Catalog Channel",
    channel_id = "UC-catalog",
    channel_url = BASE .. "/c/catalog",
    timestamp = 1700000000, -- 2023-11-14 22:13:20 UTC
    duration = 3725.5,
    view_count = 12345,
    like_count = 678,
    age_limit = 0,
    live_status = "not_live",
    tags = { "cats", "tests" },
    categories = { "Pets" },
    thumbnails = {
      { url = BASE .. "/thumb/" .. id .. "/small.jpg", width = 320, height = 180, preference = -1 },
      { url = BASE .. "/thumb/" .. id .. "/large.jpg", width = 1280, height = 720, id = "large" },
    },
    chapters = {
      { start_time = 0, end_time = 60, title = "Intro" },
      { start_time = 60, title = "Main" },
    },
    subtitles = {
      en = { { url = BASE .. "/subs/" .. id .. ".en.vtt", ext = "vtt", name = "English" } },
      de = { { url = BASE .. "/subs/" .. id .. ".de.vtt" } },
    },
    media = {
      { kind = "video", url = BASE .. "/media/" .. id .. "/720.mp4", format_id = "720p", width = 1280, height = 720,
        fps = 30, vcodec = "avc1.64001F", acodec = "mp4a.40.2", bitrate_kbps = 2500, filesize = 1048576,
        format_note = "720p" },
      { kind = "video", url = BASE .. "/media/" .. id .. "/master.m3u8", format_id = "hls", vcodec = "avc1.640028" },
      { kind = "audio", url = BASE .. "/media/" .. id .. "/audio.m4a", ext = "m4a", acodec = "mp4a.40.2",
        abr_kbps = 128, asr = 44100, audio_channels = 2, language = "en" },
      { kind = "image", url = BASE .. "/poster/" .. id .. ".jpg", format_id = "poster" },
    },
  }
end

local function playlist_page(n)
  local entries = {}
  for i = 1, 3 do
    local id = tostring((n - 1) * 3 + i)
    entries[i] = { type = "url", url = BASE .. "/video/" .. id, id = id, title = "Catalog video " .. id, duration = 60 * i }
  end
  return entries
end

local function search_page(query, offset)
  local entries = {}
  for i = offset + 1, math.min(offset + SEARCH_PAGE, SEARCH_TOTAL) do
    entries[#entries + 1] = { type = "url", url = BASE .. "/video/s" .. i, title = query .. " " .. i }
  end
  local next_offset = offset + SEARCH_PAGE
  return {
    type = "playlist",
    entries = entries,
    next_page = next_offset < SEARCH_TOTAL and ("search:" .. next_offset .. ":" .. query) or nil,
  }
end

local bad = {
  unknown_field = function() return { title = "x", colour = "red", media = { { kind = "video", url = BASE .. "/a.mp4" } } } end,
  bad_date = function() return { upload_date = "2023-11-14", media = { { kind = "video", url = BASE .. "/a.mp4" } } } end,
  chapters_order = function()
    return { chapters = { { start_time = 10 }, { start_time = 5 } }, media = { { kind = "video", url = BASE .. "/a.mp4" } } }
  end,
  media_on_playlist = function() return { type = "playlist", media = {}, entries = {} } end,
  nested_playlist = function() return { type = "playlist", entries = { { type = "playlist" } } } end,
  url_without_url = function() return { type = "url" } end,
  bad_codec = function() return { media = { { kind = "video", url = BASE .. "/a.mp4", vcodec = "avc1 64" } } } end,
  empty_entry = function() return { type = "playlist", entries = { { title = "no media" } } } end,
  bad_type = function() return { type = "album" } end,
  bad_range = function() return { media = { { kind = "video", url = BASE .. "/a.mp4", dynamic_range = "HDR9" } } } end,
  bad_drm = function() return { media = { { kind = "video", url = BASE .. "/a.mp4", has_drm = 1 } } } end,
}

return {
  name = "catalog",
  hosts = { "catalog.example" },
  search_prefix = "catsearch",

  extract = function(url)
    local path = url:match("^https://catalog%.example(/.*)$")
    if not path then return nil end
    local id = path:match("^/video/([%w]+)$")
    if id then return video(id) end
    local n = path:match("^/playlist/(%d+)$")
    if n then
      return {
        type = "playlist",
        id = "PL" .. n,
        title = "Catalog playlist",
        uploader = "Catalog Channel",
        playlist_count = 9,
        entries = playlist_page(1),
        next_page = "playlist:2",
      }
    end
    if path == "/transparent" then
      return { type = "playlist", title = "Transparent", entries = {
        { type = "url", transparent = true, url = BASE .. "/video/7", id = "t7", title = "Entry title", duration = 61 },
        { type = "url", url = BASE .. "/video/8", id = "t8", title = "Plain entry" },
      } }
    end
    if path == "/inline" then
      return { type = "playlist", title = "Inline", entries = { video("i1"), { type = "url", url = "https://elsewhere.example/v" } } }
    end
    if path == "/formats" then
      local M = BASE .. "/media/f/"
      return {
        id = "formats", title = "Many formats", duration = 100,
        media = {
          { kind = "video", url = M .. "137.mp4", format_id = "137", ext = "mp4", vcodec = "avc1.640028", acodec = "none",
            width = 1920, height = 1080, bitrate_kbps = 4000 },
          { kind = "audio", url = M .. "140.m4a", format_id = "140", ext = "m4a", acodec = "mp4a.40.2", abr_kbps = 128,
            bitrate_kbps = 128, language = "en" },
          { kind = "video", url = M .. "18.mp4", format_id = "18", ext = "mp4", vcodec = "avc1.42001E", acodec = "mp4a.40.2",
            width = 640, height = 360, bitrate_kbps = 600 },
          { kind = "video", url = M .. "248.webm", format_id = "248", ext = "webm", vcodec = "vp9", acodec = "none",
            width = 1920, height = 1080, bitrate_kbps = 3000 },
          { kind = "audio", url = M .. "251.webm", format_id = "251", ext = "webm", acodec = "opus", abr_kbps = 160,
            bitrate_kbps = 160, language = "en" },
          { kind = "video", url = M .. "hdr.mp4", format_id = "hdr", ext = "mp4", vcodec = "av01.0.13M.10", acodec = "none",
            width = 3840, height = 2160, bitrate_kbps = 12000, dynamic_range = "HDR10", preference = -2000 },
          { kind = "video", url = M .. "drm.mp4", format_id = "drm", ext = "mp4", vcodec = "avc1.640033", acodec = "mp4a.40.2",
            width = 3840, height = 2160, bitrate_kbps = 15000, has_drm = true },
          { kind = "image", url = BASE .. "/poster/formats.jpg" },
        },
      }
    end
    if path == "/live" then
      return {
        id = "live", title = "Live", live_status = "is_live",
        media = {
          { kind = "video", url = BASE .. "/media/live/v.m3u8", format_id = "v", protocol = "hls", vcodec = "avc1.640028",
            acodec = "none", height = 1080 },
          { kind = "audio", url = BASE .. "/media/live/a.m3u8", format_id = "a", protocol = "hls", acodec = "mp4a.40.2" },
          { kind = "video", url = BASE .. "/media/live/av.m3u8", format_id = "av", protocol = "hls", height = 480 },
          -- The same stream read from its start, for --live-from-start.
          { kind = "video", url = BASE .. "/media/live/start-v.m3u8", format_id = "start-v", protocol = "hls",
            vcodec = "avc1.640028", acodec = "none", height = 1080, is_from_start = true },
          { kind = "audio", url = BASE .. "/media/live/start-a.m3u8", format_id = "start-a", protocol = "hls",
            acodec = "mp4a.40.2", is_from_start = true },
        },
      }
    end
    if path == "/live-now" then
      return {
        id = "live-now", title = "Live now", is_live = true,
        media = {
          { kind = "video", url = BASE .. "/media/live/av.m3u8", format_id = "av", protocol = "hls", height = 480 },
        },
      }
    end
    local target = path:match("^/embed%-of/(%w+)$")
    if target then return { type = "url", url = BASE .. "/video/" .. target } end
    if path == "/loop" then return { type = "url", url = BASE .. "/loop" } end
    if path == "/hop1" then return { type = "url", url = BASE .. "/hop2" } end
    if path == "/hop2" then return { type = "url", url = BASE .. "/hop3" } end
    if path == "/hop3" then return { type = "url", url = BASE .. "/video/end" } end
    local case = path:match("^/bad/([%w_]+)$")
    if case and bad[case] then return bad[case]() end
    return nil
  end,

  search = function(query, limit)
    if limit ~= nil and math.type(limit) ~= "integer" then error("limit must be an integer or nil") end
    return search_page(query, 0)
  end,

  page = function(token)
    local p = token:match("^playlist:(%d+)$")
    if p then
      p = tonumber(p)
      return { type = "playlist", entries = playlist_page(p), next_page = p < 3 and ("playlist:" .. (p + 1)) or nil }
    end
    local offset, query = token:match("^search:(%d+):(.*)$")
    if offset then return search_page(query, tonumber(offset)) end
    error("unknown page token " .. token)
  end,
}
