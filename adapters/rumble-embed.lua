-- Rumble videos by their embed link (rumble.com/embed/<id>), as yt-dlp's RumbleEmbedIE reads
-- them from Rumble's embedJS API: plain MP4, WebM and audio files, HLS playlists, the
-- timeline preview, captions, and live streams with their state.

local VALID = [[https?://(?:www\.)?rumble\.com/embed/(?:[0-9a-z]+\.)?(?P<id>[0-9a-z]+)]]

local function tbl(v)
  if type(v) == "table" and v ~= mmrl.null then return v end
  return nil
end

local function truthy(v)
  return v ~= nil and v ~= mmrl.null and v ~= false and v ~= "" and v ~= 0
end

local function is_object(v)
  return tbl(v) ~= nil and mmrl.json_encode(v):sub(1, 1) == "{"
end

-- Python's ==: false equals 0 and true equals 1.
local function number_of(v)
  if v == false then return 0 end
  if v == true then return 1 end
  if type(v) == "number" then return v end
  return nil
end

-- _extract_m3u8_formats with fatal=False.
local function m3u8_formats(url, video_id, live)
  mmrl.report(video_id .. ": Downloading m3u8 information")
  local r = mmrl.fetch(url, { fatal = false, note = "Failed to download m3u8 information", video_id = video_id })
  if not r then return {} end
  local formats = mmrl.m3u8_formats(r.body, r.url, { id = "hls", ext = "mp4", live = live })
  return formats or {}
end

return {
  name = "RumbleEmbed",
  hosts = { "rumble.com", "www.rumble.com" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local video_id = m.id

    mmrl.report(video_id .. ": Downloading JSON metadata")
    local r = mmrl.fetch("https://rumble.com/embedJS/u3/?request=video&ver=2&v=" .. video_id, {
      require_ok = true, note = "Unable to download JSON metadata", video_id = video_id,
    })
    local video = tbl(mmrl.json_decode(r.body)) or {}

    local sys = tbl(video.sys)
    if sys and truthy(sys.msg) then mmrl.warn(tostring(sys.msg), video_id) end

    local live = number_of(video.live)
    local live_status
    if live == 0 then
      live_status = (video.livestream_has_dvr == nil or video.livestream_has_dvr == mmrl.null) and "not_live" or "was_live"
    elseif live == 1 then
      live_status = truthy(video.livestream_has_dvr) and "is_upcoming" or "was_live"
    elseif live == 2 then
      live_status = "is_live"
    end

    local formats = {}
    local ua = tbl(video.ua) or {}
    for _, format_type in ipairs(mmrl.keys(ua)) do
      local format_info = ua[format_type]
      local list = {}
      if is_object(format_info) then
        for _, height in ipairs(mmrl.keys(format_info)) do
          local video_info = tbl(format_info[height])
          if video_info then
            local meta = tbl(video_info.meta)
            if not truthy(meta and mmrl.int_or_none(meta.h)) then
              if not meta then
                meta = {}
                video_info.meta = meta
              end
              meta.h = height
            end
          end
          list[#list + 1] = format_info[height]
        end
      else
        list = tbl(format_info) or {}
      end

      for _, video_info in ipairs(list) do
        video_info = tbl(video_info) or {}
        local meta = tbl(video_info.meta) or {}
        if truthy(video_info.url) and format_type ~= "tar" then
          if format_type == "hls" then
            -- With the default query Rumble lists HLS variants that repeat the files; without it, tar files.
            if meta.live == true and live == 1 then live_status = "post_live" end
            for _, f in ipairs(m3u8_formats(video_info.url, video_id, live_status == "is_live")) do
              formats[#formats + 1] = f
            end
          else
            local is_timeline = format_type == "timeline"
            local is_audio = format_type == "audio"
            formats[#formats + 1] = {
              kind = is_audio and "audio" or "video",
              acodec = is_timeline and "none" or nil,
              vcodec = is_audio and "none" or nil,
              url = video_info.url,
              format_id = mmrl.join_nonempty({ format_type, mmrl.format_field(meta, "h", "%sp") }),
              format_note = is_timeline and "Timeline" or nil,
              fps = (not (is_timeline or is_audio)) and mmrl.float_or_none(video.fps) or nil,
              bitrate_kbps = mmrl.int_or_none(meta.bitrate),
              filesize = mmrl.int_or_none(meta.size),
              width = mmrl.int_or_none(meta.w),
              height = mmrl.int_or_none(meta.h),
            }
          end
        end
      end
    end

    local subtitles = mmrl.ordered()
    local cc = tbl(video.cc) or {}
    for _, lang in ipairs(mmrl.keys(cc)) do
      local sub_info = tbl(cc[lang]) or {}
      if truthy(sub_info.path) then
        local name = sub_info.language
        subtitles[lang] = { { url = sub_info.path, name = truthy(name) and name or "" } }
      end
    end

    local author = tbl(video.author) or {}
    local thumbnails = {}
    local t = tbl(video.t) or {}
    for _, key in ipairs(mmrl.keys(t)) do
      local thumb = tbl(t[key])
      if thumb and type(thumb.i) == "string" then
        local w, h = thumb.w, thumb.h
        thumbnails[#thumbnails + 1] = {
          url = thumb.i,
          width = w ~= mmrl.null and w or nil,
          height = h ~= mmrl.null and h or nil,
        }
      end
    end
    if #thumbnails == 0 and truthy(video.i) then thumbnails = { { url = video.i } } end

    local duration
    if live_status ~= "is_live" and live_status ~= "post_live" then duration = mmrl.int_or_none(video.duration) end

    local function str(v)
      if type(v) == "string" then return v end
      return nil
    end

    return {
      id = video_id,
      title = str(video.title) and mmrl.html_unescape(video.title) or nil,
      media = formats,
      subtitles = subtitles,
      thumbnails = thumbnails,
      timestamp = mmrl.parse_iso8601(str(video.pubDate)),
      channel = str(author.name),
      channel_url = str(author.url),
      duration = duration,
      uploader = str(author.name),
      live_status = live_status,
    }
  end,
}
