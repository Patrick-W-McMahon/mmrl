-- Bandcamp tracks (artist.bandcamp.com/track/...), as yt-dlp's BandcampIE reads them
-- from the page's data-tralbum and data-embed attributes and the free download page.
--
-- yt-dlp retries a "Client Challenge" page with browser impersonation, which mmrl
-- does not do: such a page ends with yt-dlp's message for a missing impersonation target.

local VALID = [[https?://(?P<uploader>[^/]+)\.bandcamp\.com/track/(?P<id>[^/?#&]+)]]

local function tbl(v)
  if type(v) == "table" then return v end
  return nil
end

-- Python truthiness for the values a JSON page gives.
local function truthy(v)
  if v == nil or v == mmrl.null or v == false or v == 0 or v == "" then return false end
  if type(v) == "table" then return next(v) ~= nil end
  return true
end

local function first(...)
  for i = 1, select("#", ...) do
    local v = select(i, ...)
    if truthy(v) then return v end
  end
  return nil
end

local function nn(v)
  if v == mmrl.null then return nil end
  return v
end

-- BandcampBaseIE._download_webpage, without the impersonated retry.
local function download_webpage(url, video_id, note)
  mmrl.report(video_id .. ": " .. (note or "Downloading webpage"))
  local page = mmrl.fetch(url, { require_ok = true, note = "Unable to download webpage", video_id = video_id })
  if mmrl.html_extract_title(page.body) == "Client Challenge" then
    mmrl.fail("The extractor is attempting impersonation, but no impersonate target is available. See  " ..
      "https://github.com/yt-dlp/yt-dlp#impersonation  for information on installing the required dependencies", video_id)
  end
  return page
end

-- _extract_data_attr: the JSON in a data-<attr> attribute.
local function data_attr(webpage, video_id, attr, fatal)
  local text = mmrl.html_search_regex("data-" .. attr .. [[=(["\'])({.+?})\1]], webpage, attr .. " data",
    { group = 2, video_id = video_id })
  local ok, value = pcall(mmrl.json_decode, text)
  if ok then return value end
  if fatal == false then
    mmrl.warn("Failed to parse JSON: " .. tostring(value), video_id)
    return nil
  end
  mmrl.fail("Failed to parse JSON", video_id, { expected = false })
end

return {
  name = "Bandcamp",
  hosts = { "*.bandcamp.com" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local title, uploader = m.id, m.uploader
    local webpage = download_webpage(url, title).body
    local tralbum = data_attr(webpage, title, "tralbum")
    local thumbnail = mmrl.og_search_thumbnail(webpage)

    local track_id, track, track_number, duration
    local media = {}
    local trackinfo = tbl(tralbum.trackinfo)
    local track_info = trackinfo and tbl(trackinfo[1])
    if track_info and truthy(track_info) then
      local file = tbl(track_info.file)
      if file then
        for _, format_id in ipairs(mmrl.keys(file)) do
          local format_url = file[format_id]
          if mmrl.url_or_none(format_url) then
            local ext, abr_str = format_id:match("^([^-]*)-(.*)$")
            if not ext then error("Bandcamp: format id " .. format_id .. " has no bitrate") end
            media[#media + 1] = {
              kind = "audio",
              format_id = format_id,
              url = mmrl.proto_relative_url(format_url, "http:"),
              ext = ext,
              vcodec = "none",
              acodec = ext,
              abr_kbps = mmrl.int_or_none(abr_str),
            }
          end
        end
      end
      track = nn(track_info.title)
      track_id = mmrl.str_or_none(first(track_info.track_id, track_info.id))
      track_number = mmrl.int_or_none(track_info.track_num)
      duration = mmrl.float_or_none(track_info.duration)
    end

    local embed = data_attr(webpage, title, "embed", false) or {}
    local current = first(tralbum.current) or {}
    local artist = first(embed.artist, current.artist, tralbum.artist)
    local album_artist = mmrl.html_search_regex(
      [[<h3 class="albumTitle">[\S\s]*?by\s*<span>\s*<a href="[^>]+">\s*([^>]+?)\s*</a>]],
      webpage, "album artist", { fatal = false })
    local timestamp = mmrl.unified_timestamp(nn(first(current.publish_date, tralbum.album_publish_date)))

    local download_link = first(tralbum.freeDownloadPage)
    if download_link then
      track_id = mmrl.str_or_none(tralbum.id) or "None"
      local download_webpage_ = download_webpage(download_link, track_id, "Downloading free downloads page").body
      local blob = data_attr(download_webpage_, title, "blob")

      local info
      for _, key in ipairs({ "digital_items", "download_items" }) do
        local items = tbl(blob[key])
        if items and tbl(items[1]) then info = items[1]; break end
      end
      if info and truthy(info) then
        local downloads = tbl(info.downloads)
        if downloads then
          if not truthy(track) then track = nn(info.title) end
          if not truthy(artist) then artist = nn(info.artist) end
          if not truthy(thumbnail) then thumbnail = nn(info.thumb_url) end

          local download_formats = {}
          local list = tbl(blob.download_formats)
          if list then
            for _, f in ipairs(list) do
              local name, ext = f.name, f.file_extension
              if type(name) == "string" and type(ext) == "string" then
                download_formats[name] = ext:match("^%.*(.-)%.*$")
              end
            end
          end

          for _, key in ipairs(mmrl.keys(downloads)) do
            local f = downloads[key]
            local format_url = tbl(f) and f.url
            if truthy(format_url) then
              -- The stat URL, as Bandcamp's download page builds it.
              local stat_url = mmrl.update_url_query((format_url:gsub("/download/", "/statdownload/")),
                { { ".rand", math.random(0, 1 << 40) } })
              local format_id = first(f.encoding_name) or key
              mmrl.report(track_id .. ": Downloading " .. format_id .. " JSON")
              local r = mmrl.fetch(stat_url, { fatal = false, note = "Unable to download JSON metadata", video_id = track_id })
              local stat
              if r then
                local s = r.body
                local a, b = s:find("{", 1, true), nil
                for i = #s, 1, -1 do if s:sub(i, i) == "}" then b = i; break end end
                if not a or not b then
                  mmrl.warn("Failed to parse JSON: substring not found", track_id)
                else
                  local ok, v = pcall(mmrl.json_decode, s:sub(a, b))
                  if ok then stat = v else mmrl.warn("Failed to parse JSON: " .. tostring(v), track_id) end
                end
              end
              local retry_url = truthy(stat) and type(stat) == "table" and mmrl.url_or_none(nn(stat.retry_url))
              if retry_url then
                local codec = format_id:match("^[^-]*")
                media[#media + 1] = {
                  kind = "audio",
                  url = mmrl.proto_relative_url(retry_url, "http:"),
                  ext = download_formats[format_id],
                  format_id = format_id,
                  format_note = nn(f.description),
                  filesize = mmrl.parse_filesize(nn(f.size_mb)),
                  vcodec = "none",
                  acodec = codec,
                }
              end
            end
          end
        end
      end
    end

    local full_title = track
    if truthy(artist) then full_title = (mmrl.str_or_none(artist) or "None") .. " - " .. (mmrl.str_or_none(track) or "None") end

    if not truthy(duration) then
      duration = mmrl.float_or_none(mmrl.html_search_meta("duration", webpage, nil, { default = mmrl.null }))
    end

    local tags = {}
    for _, t in ipairs(mmrl.get_elements_by_class("tag", webpage)) do tags[#tags + 1] = mmrl.clean_html(t) end

    return {
      id = track_id,
      title = full_title,
      thumbnail = thumbnail,
      uploader = artist,
      uploader_id = uploader,
      uploader_url = "https://" .. uploader .. ".bandcamp.com",
      timestamp = timestamp,
      release_timestamp = mmrl.unified_timestamp(nn(tralbum.album_release_date)),
      duration = duration,
      track = track,
      track_number = track_number,
      track_id = track_id,
      artist = artist,
      album = nn(embed.album_title),
      album_artist = album_artist,
      media = media,
      tags = tags,
    }
  end,
}
