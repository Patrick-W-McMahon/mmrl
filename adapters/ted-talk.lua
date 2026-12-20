-- TED talks (www.ted.com/talks/...), as yt-dlp's TedTalkIE reads them from the page's Next.js data.

local function str(v)
  if type(v) == "string" and v ~= "" then return v end
  return nil
end

local function tbl(v)
  if type(v) == "table" then return v end
  return {}
end

local function talk_id(url)
  local m = mmrl.re_match([[https?://www\.ted\.com/(?:talks)(?:/lang/[^/#?]+)?/(?P<id>[\w-]+)]], url)
  return m and m.id
end

local function append(list, items)
  for _, item in ipairs(items or {}) do list[#list + 1] = item end
end

-- yt-dlp's _merge_subtitles: the lists of each language joined, without repeats.
local function merge_subtitles(into, from)
  for lang, list in pairs(from or {}) do
    local have = into[lang] or {}
    for _, sub in ipairs(list) do
      local seen = false
      for _, s in ipairs(have) do
        if s.url == sub.url then seen = true end
      end
      if not seen then have[#have + 1] = sub end
    end
    into[lang] = have
  end
end

return {
  name = "TedTalk",
  hosts = { "www.ted.com" },
  urls = { [[https?://www\.ted\.com/(?:talks)(?:/lang/[^/#?]+)?/(?P<id>[\w-]+)]] },

  extract = function(url)
    local display_id = talk_id(url)
    if not display_id then return nil end

    mmrl.report(display_id .. ": Downloading webpage")
    local page = mmrl.fetch(url, { require_ok = true, note = "Unable to download webpage", video_id = display_id })
    local webpage = page.body
    local next_data = mmrl.search_nextjs_data(webpage, display_id)
    local talk_info = next_data.props.pageProps.videoData
    local video_id = tostring(talk_info.id)
    local player_data = talk_info.videoPlayerData
    if type(player_data) ~= "table" then player_data = {} end

    local media, subtitles = {}, {}
    local resources = tbl(player_data.resources)
    local keys = {}
    for key in pairs(resources) do keys[#keys + 1] = key end
    table.sort(keys)
    for _, format_id in ipairs(keys) do
      local res = resources[format_id]
      if format_id == "hls" then
        local stream_url = type(res) == "table" and mmrl.url_or_none(res.stream)
        if stream_url then
          mmrl.report(video_id .. ": Downloading m3u8 information")
          local ok, r = pcall(mmrl.fetch, stream_url, { require_ok = true })
          if ok then
            local formats, subs = mmrl.m3u8_formats(r.body, r.url, { id = format_id, ext = "mp4" })
            if formats then
              append(media, formats)
              merge_subtitles(subtitles, subs)
            end
          else
            mmrl.warn("Failed to download m3u8 information: " .. tostring(r), video_id)
          end
        end
      elseif type(res) == "table" and format_id == "h264" then
        for _, resource in ipairs(res) do
          local h264_url = type(resource) == "table" and str(resource.file)
          if h264_url then
            local bitrate = mmrl.int_or_none(resource.bitrate)
            media[#media + 1] = {
              kind = "video",
              url = h264_url,
              format_id = format_id .. "-" .. tostring(bitrate == nil and "None" or bitrate) .. "k",
              bitrate_kbps = bitrate,
            }
          end
        end
      end
      -- RTMP resources are left out: mmrl reads only http(s) media.
    end

    local audio_download = str(talk_info.audioDownload)
    if audio_download then
      media[#media + 1] = { kind = "audio", url = audio_download, format_id = "audio", vcodec = "none" }
    end

    if #media == 0 then
      local external = tbl(player_data.external)
      local service = type(external.service) == "string" and external.service or ""
      local ext_url = service:lower() == "youtube" and str(external.code) or nil
      return { type = "url", url = ext_url or external.uri }
    end

    local thumbnail = str(player_data.thumb) or mmrl.og_search_property("image", webpage)
    if thumbnail then thumbnail = thumbnail:match("^[^?]*") end

    local tags
    local targeting = player_data.targeting
    if type(targeting) == "table" and type(targeting.tag) == "string" then
      tags = {}
      for tag in (targeting.tag .. ","):gmatch("([^,]*),") do tags[#tags + 1] = tag end
    end

    local duration = talk_info.duration
    if type(duration) ~= "number" or duration == 0 then
      duration = mmrl.parse_duration(mmrl.og_search_property("video:duration", webpage))
    end

    return {
      id = video_id,
      title = str(talk_info.title) or mmrl.og_search_title(webpage),
      uploader = str(talk_info.presenterDisplayName),
      thumbnail = thumbnail,
      description = str(talk_info.description) or mmrl.og_search_description(webpage),
      subtitles = subtitles,
      media = media,
      duration = duration,
      view_count = mmrl.str_to_int(talk_info.viewedCount),
      upload_date = mmrl.unified_strdate(talk_info.publishedAt),
      release_date = mmrl.unified_strdate(talk_info.recordedOn),
      tags = tags,
    }
  end,
}
