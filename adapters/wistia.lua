-- Wistia (wistia.com, wistia.net): embedded videos, playlists and channels from Wistia's embed
-- JSON, as yt-dlp's WistiaIE, WistiaPlaylistIE and WistiaChannelIE read them.

local VARIANT = ...

local ID = [[(?P<id>[a-z0-9]{10})]]
local BASE = [[https?://(?:\w+\.)?wistia\.(?:net|com)/(?:embed/)?]]
local EMBED_BASE = "http://fast.wistia.net/embed/"
local HOSTS = { "wistia.net", "*.wistia.net", "wistia.com", "*.wistia.com" }

local MEDIA_VALID = [[(?:wistia:|]] .. BASE .. [[(?:iframe|medias)/)]] .. ID
local PLAYLIST_VALID = BASE .. [[playlists/]] .. ID
local CHANNEL_VALID = [[(?:wistiachannel:|]] .. BASE .. [[channel/)]] .. ID

-- JSON null comes back as mmrl.null; treat it as missing.
local function v(x)
  if x == mmrl.null then return nil end
  return x
end

local function is_table(x) return type(x) == "table" and x ~= mmrl.null end

-- Python's truthiness, for values read from JSON.
local function truthy(x)
  x = v(x)
  if x == nil or x == false or x == "" or x == 0 then return false end
  if type(x) == "table" then return next(x) ~= nil end
  return true
end

-- str() of a JSON value, as an f-string writes it.
local function py_str(x)
  x = v(x)
  if x == nil then return "None" end
  if x == true then return "True" end
  if x == false then return "False" end
  return mmrl.str_or_none(x) or tostring(x)
end

local function get(t, ...)
  for _, k in ipairs({ ... }) do
    if not is_table(t) then return nil end
    t = v(t[k])
  end
  return t
end

-- yt-dlp's _download_embed_config: the embed JSON of a media, playlist or channel.
local function download_embed_config(config_type, config_id, referer)
  local base_url = EMBED_BASE .. config_type .. "/" .. config_id
  local video_password = mmrl.video_password()
  local url = base_url .. ".json"
  if video_password ~= nil then
    url = mmrl.update_url_query(url, { { "password", video_password } })
  end
  mmrl.report(config_id .. ": Downloading JSON metadata")
  local r = mmrl.fetch(url, {
    headers = { Referer = referer:sub(1, 4) == "http" and referer or base_url },
    require_ok = true, note = "Unable to download JSON metadata", video_id = config_id,
  })
  local embed_config = mmrl.parse_json(r.body, config_id)

  local err = get(embed_config, "error")
  if truthy(err) then
    mmrl.fail("Error while getting the playlist: " .. py_str(err), config_id)
  end

  local media = get(embed_config, "media")
  local on
  for _, key in ipairs({ "embed_options", "embedOptions" }) do
    on = get(media, key, "plugin", "passwordProtectedVideo", "on")
    if on ~= nil then break end
  end
  if on == "true" then
    if video_password ~= nil then
      mmrl.fail("Invalid video password", config_id)
    end
    mmrl.fail("This content is password-protected. Use the --video-password option", config_id)
  end

  return embed_config
end

-- yt-dlp's _get_real_ext: a ".bin" link's real extension, from a HEAD request.
local function real_ext(url)
  local ext = mmrl.determine_ext(url, "bin")
  if ext == "bin" then
    mmrl.report("Checking media extension")
    local r = mmrl.fetch(url, { method = "HEAD", fatal = false, note = "HEAD request returned error" })
    if r then ext = mmrl.urlhandle_detect_ext(r, "bin") end
  end
  if ext == "mov" then return "mp4" end
  return ext
end

-- str.replace: every copy of `old` in `s`.
local function replace(s, old, new)
  return (s:gsub(old:gsub("%p", "%%%0"), (new:gsub("%%", "%%%%"))))
end

local function extract_media(embed_config)
  local data = get(embed_config, "media")
  local video_id = get(data, "hashedId")
  local title = get(data, "name")

  local media = {}
  local thumbnails = {}
  local assets = get(data, "assets")
  for _, a in ipairs(is_table(assets) and assets or {}) do
    local aurl = get(a, "url")
    local astatus = get(a, "status")
    local atype = get(a, "type")
    if not truthy(aurl) then
      -- yt-dlp skips an asset with no link.
    elseif (astatus ~= nil and astatus ~= 2) or atype == "preview" or atype == "storyboard" then
      -- Not ready, or not a playable rendition.
    elseif atype == "still" or atype == "still_image" then
      thumbnails[#thumbnails + 1] = {
        url = replace(aurl, ".bin", "." .. real_ext(aurl)),
        width = mmrl.int_or_none(get(a, "width")),
        height = mmrl.int_or_none(get(a, "height")),
        filesize = mmrl.int_or_none(get(a, "size")),
      }
    else
      local aext = get(a, "ext")
      if not truthy(aext) then aext = real_ext(aurl) end
      local display_name = get(a, "display_name")
      local format_id = atype
      if type(atype) == "string" and atype:sub(-6) == "_video" and truthy(display_name) then
        format_id = atype:sub(1, -7) .. "-" .. py_str(display_name)
      end
      local tbr = mmrl.int_or_none(get(a, "bitrate"))
      if tbr == 0 then tbr = nil end
      local f = {
        kind = "video",
        format_id = format_id,
        url = aurl,
        bitrate_kbps = tbr,
        quality = atype == "original" and 1 or nil,
      }
      if display_name == "Audio" then
        f.kind = "audio"
        f.vcodec = "none"
      else
        f.width = mmrl.int_or_none(get(a, "width"))
        f.height = mmrl.int_or_none(get(a, "height"))
        f.vcodec = get(a, "codec")
      end
      if get(a, "container") == "m3u8" or aext == "m3u8" then
        local ts = {}
        for key, value in pairs(f) do ts[key] = value end
        ts.ext = "ts"
        if type(format_id) == "string" then ts.format_id = replace(format_id, "hls-", "ts-") end
        ts.url = replace(aurl, ".bin", ".ts")
        -- yt-dlp works the protocol out from the link, so a link still ending in .m3u8 stays HLS.
        if mmrl.determine_ext(ts.url) == "m3u8" then ts.protocol = "hls" end
        media[#media + 1] = ts
        f.ext = "mp4"
        f.protocol = "hls"
      else
        f.container = get(a, "container")
        f.ext = aext
        f.filesize = mmrl.int_or_none(get(a, "size"))
      end
      media[#media + 1] = f
    end
  end

  local subtitles = mmrl.ordered()
  local captions = get(data, "captions")
  for _, caption in ipairs(is_table(captions) and captions or {}) do
    local language = get(caption, "language")
    if truthy(language) then
      subtitles[language] = {
        { url = EMBED_BASE .. "captions/" .. video_id .. ".vtt?language=" .. language },
      }
    end
  end

  return {
    id = video_id,
    title = title,
    description = get(data, "seoDescription"),
    media = media,
    thumbnails = thumbnails,
    duration = mmrl.float_or_none(get(data, "duration")),
    timestamp = mmrl.int_or_none(get(data, "createdAt")),
    subtitles = subtitles,
  }
end

local function extract(url)
  local m = mmrl.re_match(MEDIA_VALID, url)
  if not m then return nil end
  return extract_media(download_embed_config("medias", m.id, url))
end

local function extract_playlist(url)
  local m = mmrl.re_match(PLAYLIST_VALID, url)
  if not m then return nil end
  local playlist_id = m.id
  local playlist = download_embed_config("playlists", playlist_id, url)

  local entries = {}
  local medias = get(playlist, 1, "medias")
  for _, item in ipairs(is_table(medias) and medias or {}) do
    local embed_config = get(item, "embed_config")
    if truthy(embed_config) then
      entries[#entries + 1] = extract_media(embed_config)
    end
  end
  return { type = "playlist", id = playlist_id, entries = entries }
end

-- yt-dlp's _extract_url_media_id: the video a channel link opens on.
local function url_media_id(url)
  local m = mmrl.re_search([[(?:wmediaid|wvideo(?:id)?)]?=(?P<id>[a-z0-9]{10})]], mmrl.urllib.unquote_plus(url))
  return m and m.id or nil
end

local function extract_channel(url)
  local m = mmrl.re_match(CHANNEL_VALID, url)
  if not m then return nil end
  local channel_id = m.id
  local media_id = url_media_id(url)
  if not mmrl.yes_playlist(channel_id, media_id, { playlist_label = "channel" }) then
    return { type = "url", url = "wistia:" .. media_id, ie = "Wistia" }
  end

  local ok, data = pcall(download_embed_config, "channel", channel_id, url)
  if not ok then
    -- Some channels answer 403 from the JSON API.
    mmrl.warn("Failed to download channel data from API, falling back to webpage.")
    mmrl.report(channel_id .. ": Downloading webpage")
    local page = mmrl.fetch("https://fast.wistia.net/embed/channel/" .. channel_id, {
      require_ok = true, note = "Unable to download webpage", video_id = channel_id,
    })
    -- As in yt-dlp, the channel id stands in when the page has no data.
    local jsonp = mmrl.search_regex("wchanneljsonp-" .. channel_id .. [['\]\s*=[^"]*"([A-Za-z0-9=/]*)]],
      page.body, "jsonp", { default = channel_id })
    local decoded_ok, decoded = pcall(mmrl.b64decode, jsonp)
    if not decoded_ok then
      local reason = tostring(decoded):gsub("^binascii%.Error: ", "")
      mmrl.fail("Failed to parse JSON (caused by Error('" .. reason .. "'))", channel_id, { expected = false })
    end
    data = mmrl.parse_json(mmrl.urllib.unquote_plus(decoded), channel_id)
  end

  local series = get(data, "series", 1)
  if not is_table(series) then series = {} end

  local entries = {}
  local sections = get(series, "sections")
  for _, section in ipairs(is_table(sections) and sections or {}) do
    for _, key in ipairs({ "videos", "episodes" }) do
      local list = get(section, key)
      for _, video in ipairs(is_table(list) and list or {}) do
        local hashed_id = get(video, "hashedId")
        if truthy(hashed_id) then
          entries[#entries + 1] = {
            type = "url", url = "wistia:" .. py_str(hashed_id), ie = "Wistia", title = get(video, "name"),
          }
        end
      end
    end
  end

  local title = get(series, "title")
  return {
    type = "playlist",
    id = channel_id,
    title = truthy(title) and title or nil,
    description = get(series, "description"),
    entries = entries,
  }
end

if VARIANT == "WistiaPlaylist" then
  return { name = "WistiaPlaylist", key = "WistiaPlaylist", hosts = HOSTS, urls = { PLAYLIST_VALID },
    extract = extract_playlist }
elseif VARIANT == "WistiaChannel" then
  return { name = "WistiaChannel", key = "WistiaChannel", hosts = HOSTS, schemes = { "wistiachannel" },
    urls = { CHANNEL_VALID }, extract = extract_channel }
end

return {
  name = "Wistia",
  key = "Wistia",
  hosts = HOSTS,
  schemes = { "wistia" },
  urls = { MEDIA_VALID },
  variants = { "WistiaPlaylist", "WistiaChannel" },
  extract = extract,
}
