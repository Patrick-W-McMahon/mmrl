-- Medal (medal.tv): game clips from Medal's content API, as yt-dlp's MedalTVIE reads them.

local VALID = [[https?://(?:www\.)?medal\.tv/games/[^/?#&]+/clips/(?P<id>[^/?#&]+)]]

local function is_table(x) return type(x) == "table" and x ~= mmrl.null end

-- traverse_obj's {str}: text, or nothing.
local function str(x)
  if type(x) == "string" then return x end
  return nil
end

return {
  name = "MedalTV",
  hosts = { "medal.tv", "www.medal.tv" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local video_id = m.id

    mmrl.report(video_id .. ": Downloading JSON metadata")
    local r = mmrl.fetch("https://medal.tv/api/content/" .. video_id, {
      headers = { Accept = "application/json" },
      require_ok = true, note = "Unable to download JSON metadata", video_id = video_id,
    })
    local content = mmrl.parse_json(r.body, video_id)
    if not is_table(content) then content = {} end

    local formats = {}
    local m3u8_url = mmrl.url_or_none(content.contentUrlHls)
    if m3u8_url then
      mmrl.report(video_id .. ": Downloading m3u8 information")
      local hr = mmrl.fetch(m3u8_url, {
        require_ok = true, note = "Failed to download m3u8 information", video_id = video_id,
      })
      for _, f in ipairs(mmrl.m3u8_formats(hr.body, hr.url, { id = "hls", ext = "mp4" }) or {}) do
        formats[#formats + 1] = f
      end
    end
    local http_url = mmrl.url_or_none(content.contentUrl)
    if http_url then
      formats[#formats + 1] = { kind = "video", url = http_url, format_id = "http-source", ext = "mp4", quality = 1 }
    end

    local kept = {}
    for _, f in ipairs(formats) do
      if not f.url:find("video/privacy-protected-guest", 1, true) then kept[#kept + 1] = f end
    end
    formats = kept

    if #formats == 0 then
      -- Medal's fallback, which needs no account.
      mmrl.warn("Video formats are not available through API, falling back to social video URL")
      mmrl.report(video_id .. ": Checking social video URL")
      local sr = mmrl.fetch("https://medal.tv/api/content/" .. video_id .. "/socialVideoUrl", {
        require_ok = true, note = "Unable to download webpage", video_id = video_id,
      })
      formats[1] = { kind = "video", url = sr.url, format_id = "social-video", ext = "mp4", quality = -1 }
    end

    local poster = is_table(content.poster) and content.poster or {}
    local user_id = str(poster.userId)
    local tags
    if is_table(content.tags) then
      for _, t in ipairs(content.tags) do
        if type(t) == "string" then
          tags = tags or {}
          tags[#tags + 1] = t
        end
      end
    end

    return {
      id = video_id,
      media = formats,
      title = str(content.contentTitle),
      description = str(content.contentDescription),
      timestamp = mmrl.int_or_none(content.created, 1000),
      duration = mmrl.int_or_none(content.videoLengthSeconds),
      view_count = mmrl.int_or_none(content.views),
      like_count = mmrl.int_or_none(content.likes),
      comment_count = mmrl.int_or_none(content.comments),
      uploader = str(poster.displayName),
      uploader_id = user_id,
      uploader_url = (user_id and user_id ~= "") and ("https://medal.tv/users/" .. user_id) or nil,
      tags = tags,
      thumbnail = mmrl.url_or_none(content.thumbnailUrl),
    }
  end,
}
