-- BitChute videos (bitchute.com/video/<id>, /embed/<id> and /torrent/<hash>/<id>, on www. and old.),
-- as yt-dlp's BitChuteIE reads them from BitChute's API.

local VALID = [=[https?://(?:(?:www|old)\.)?bitchute\.com/(?:video|embed|torrent/[^/?#]+)/(?P<id>[^/?#&]+)]=]
local UPLOADER_URL = "https://www.bitchute.com/profile/%s/"
local CHANNEL_URL = "https://www.bitchute.com/channel/%s/"
-- The file servers _check_format tries in turn, after the one the API names.
local SEEDS = { "seed122", "seed125", "seed126", "seed128", "seed132", "seed150", "seed151", "seed152", "seed153",
                "seed167", "seed171", "seed177", "seed305", "seed307", "seedp29xb", "zb10-7gsop1v78" }

local function is_table(v) return type(v) == "table" and v ~= mmrl.null end
local function str(v) if type(v) == "string" then return v end end
local function get(t, ...)
  for _, k in ipairs({ ... }) do
    if not is_table(t) then return nil end
    t = t[k]
  end
  if t == mmrl.null then return nil end
  return t
end

-- format_field(template=...) with filter: nothing for a missing or empty value.
local function template(tmpl, v)
  if v == nil or v == "" then return nil end
  return tmpl:format(mmrl.str_or_none(v))
end

-- _call_api: a POST of the request as JSON to the beta API. A 403 whose reasons name a location
-- is a geo restriction; any other failure ends discovery, or only warns when the call is not fatal.
local function call_api(endpoint, data, display_id, fatal)
  local last = endpoint:match("([^/]*)$")
  local note = "Unable to download " .. last .. " API JSON"
  mmrl.report(display_id .. ": Downloading " .. last .. " API JSON")
  local r = mmrl.fetch("https://api.bitchute.com/api/beta/" .. endpoint, {
    method = "POST", body = mmrl.json_encode(data),
    headers = { Accept = "application/json", ["Content-Type"] = "application/json" },
  })
  if r.status < 200 or r.status > 299 then
    if r.status == 403 then
      local ok, decoded = pcall(mmrl.json_decode, r.body)
      local reasons = {}
      if ok and is_table(get(decoded, "errors")) then
        for _, e in ipairs(get(decoded, "errors")) do
          if get(e, "context") == "reason" and str(get(e, "message")) then reasons[#reasons + 1] = e.message end
        end
      end
      local errors = table.concat(reasons, ". ")
      if errors:find("location", 1, true) then mmrl.geo_restricted(errors, display_id) end
    end
    return mmrl.http_error(r, { note = note, video_id = display_id, fatal = fatal })
  end
  return mmrl.json_decode(r.body)
end

-- _check_format: the first file server that answers a HEAD request for the file.
local function check_format(video_url, video_id)
  local urls, seen = {}, {}
  local function add(u)
    if not seen[u] then seen[u] = true; urls[#urls + 1] = u end
  end
  add(video_url)
  for _, host in ipairs(SEEDS) do
    add((mmrl.re_sub([[(^https?://)(seed\d+)(?=\.bitchute\.com)]], "\\g<1>" .. host, video_url)))
  end
  for _, u in ipairs(urls) do
    mmrl.report(video_id .. ": Checking " .. u)
    local r, err = mmrl.fetch(u, { method = "HEAD", fatal = false, warn = false })
    if r then
      return { kind = "video", url = u, filesize = mmrl.int_or_none(r.headers["content-length"]) }
    end
    mmrl.report(video_id .. ": URL is invalid, skipping: " .. err)
  end
end

local function extract(url)
  local m = mmrl.re_match(VALID, url)
  if not m then return nil end
  local video_id = m.id
  local data = mmrl.ordered()
  data.video_id = video_id
  local media_url = get(call_api("video/media", data, video_id, true), "media_url")

  local formats = {}
  if mmrl.determine_ext(media_url) == "m3u8" then
    mmrl.report(video_id .. ": Downloading m3u8 information")
    local r = mmrl.fetch(media_url, { require_ok = true, note = "Failed to download m3u8 information", video_id = video_id })
    for _, f in ipairs(mmrl.m3u8_formats(r.body, r.url, { id = "hls", ext = "mp4", live = true }) or {}) do
      formats[#formats + 1] = f
    end
  elseif mmrl.check_formats() then
    local f = check_format(media_url, video_id)
    if f then formats[#formats + 1] = f end
  else
    formats[#formats + 1] = { kind = "video", url = media_url }
  end

  if #formats == 0 then
    mmrl.raise_no_formats("Video is unavailable. Please make sure this video is playable in the browser "
      .. "before reporting this issue.", video_id)
  end

  local video = call_api("video", data, video_id, false)
  local channel
  local channel_id = str(get(video, "channel", "channel_id"))
  if channel_id then
    local query = mmrl.ordered()
    query.channel_id = channel_id
    channel = call_api("channel", query, video_id, false)
  end

  local info = { id = video_id, media = formats }
  info.title = str(get(video, "video_name"))
  info.description = str(get(video, "description"))
  info.thumbnail = mmrl.url_or_none(get(video, "thumbnail_url"))
  info.channel = str(get(video, "channel", "channel_name"))
  info.channel_id = channel_id
  local channel_url = str(get(video, "channel", "channel_url"))
  if channel_url then info.channel_url = mmrl.urljoin("https://www.bitchute.com/", channel_url) end
  info.uploader_id = str(get(video, "profile_id"))
  info.uploader_url = template(UPLOADER_URL, get(video, "profile_id"))
  info.timestamp = mmrl.parse_iso8601(get(video, "date_published"))
  info.duration = mmrl.parse_duration(get(video, "duration"))
  if is_table(get(video, "hashtags")) then
    local tags = {}
    for _, t in ipairs(get(video, "hashtags")) do
      if type(t) == "string" and t ~= "" then tags[#tags + 1] = t end
    end
    if #tags > 0 then info.tags = tags end
  end
  info.view_count = mmrl.int_or_none(get(video, "view_count"))
  -- traverse_obj applies the test to a missing state too, so is_live is always there.
  info.is_live = get(video, "state_id") == "live"

  -- The channel's own details come last and win.
  info.channel = str(get(channel, "channel_name")) or info.channel
  info.channel_id = str(get(channel, "channel_id")) or info.channel_id
  info.channel_url = template(CHANNEL_URL, get(channel, "url_slug")) or info.channel_url
  info.uploader = str(get(channel, "profile_name"))
  info.uploader_id = str(get(channel, "profile_id")) or info.uploader_id
  info.uploader_url = template(UPLOADER_URL, get(channel, "profile_id")) or info.uploader_url
  return info
end

return {
  name = "BitChute",
  hosts = { "bitchute.com", "www.bitchute.com", "old.bitchute.com" },
  urls = { VALID },
  extract = extract,
}
