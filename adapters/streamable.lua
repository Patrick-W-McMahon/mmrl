-- Streamable (streamable.com): videos from its ajax API, as yt-dlp's StreamableIE reads them.

local function int(v)
  if type(v) == "number" then return math.floor(v) end
  if type(v) == "string" and v:match("^%-?%d+$") then return math.tointeger(tonumber(v)) end
  return nil
end

-- yt-dlp's float_or_none: always a float, as yt-dlp's JSON writes it (12.0).
local function num(v, scale)
  if type(v) == "string" then v = tonumber(v) end
  if type(v) ~= "number" then return nil end
  return v / (scale or 1)
end

local function str(v)
  if type(v) == "string" and v ~= "" then return v end
  return nil
end

-- "//cdn..." links become https.
local function absolute(u)
  if type(u) ~= "string" or u == "" then return nil end
  if u:sub(1, 2) == "//" then return "https:" .. u end
  return u
end

-- yt-dlp's _VALID_URL: https?://streamable.com/(e/|s/)?ID
local function video_id(url)
  local path = url:match("^[Hh][Tt][Tt][Pp][Ss]?://streamable%.com(/[^?#]*)")
  if not path then return nil end
  return path:match("^/[es]/([%w_]+)") or path:match("^/([%w_]+)")
end

return {
  name = "Streamable",
  hosts = { "streamable.com" },

  extract = function(url)
    local id = video_id(url)
    if not id then return nil end

    mmrl.report(id .. ": Downloading JSON metadata")
    local r = mmrl.fetch("https://ajax.streamable.com/videos/" .. id, {
      require_ok = true, note = "Unable to download JSON metadata", video_id = id,
    })
    local video = mmrl.json_decode(r.body)

    -- 0 uploading, 1 processing, 2 ready, 3 failed.
    if video.status ~= 2 then
      mmrl.fail("This video is currently unavailable. It may still be uploading or processing.", id)
    end

    local media = {}
    local keys = {}
    for key in pairs(type(video.files) == "table" and video.files or {}) do keys[#keys + 1] = key end
    -- JSON object order is not kept in Lua; yt-dlp lists files as the API does, and sorting decides the order anyway.
    table.sort(keys)
    for _, key in ipairs(keys) do
      local file = video.files[key]
      local link = type(file) == "table" and absolute(file.url)
      if link then
        local meta = type(file.input_metadata) == "table" and file.input_metadata or {}
        media[#media + 1] = {
          kind = "video",
          format_id = key,
          url = link,
          width = int(file.width),
          height = int(file.height),
          filesize = int(file.size),
          fps = int(file.framerate),
          vbr_kbps = num(file.bitrate, 1000),
          vcodec = mmrl.parse_codecs(str(meta.video_codec_name)).vcodec,
          acodec = mmrl.parse_codecs(str(meta.audio_codec_name)).acodec,
        }
      end
    end

    local owner = type(video.owner) == "table" and video.owner or {}
    return {
      id = id,
      title = str(video.reddit_title) or video.title,
      description = type(video.description) == "string" and video.description or nil,
      thumbnail = absolute(video.thumbnail_url),
      uploader = str(owner.user_name),
      timestamp = num(video.date_added),
      duration = num(video.duration),
      view_count = int(video.plays),
      media = media,
    }
  end,
}
