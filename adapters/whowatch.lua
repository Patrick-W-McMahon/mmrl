-- whowatch (whowatch.tv/viewer/<n>, whowatch.tv/archives/<n>): a live broadcast or an archive's HLS playlist and
-- details from whowatch's API, as yt-dlp's WhoWatchIE reads them.

local VALID = { [[https?://whowatch\.tv/(?P<type>archives|viewer)/(?P<id>\d+)]] }
local API_BASE = "https://api.whowatch.tv/lives"

local function is_dict(x) return type(x) == "table" and x ~= mmrl.null and (next(x) == nil or #x == 0) end

local function nonnull(v) if v == mmrl.null then return nil end return v end

-- Python's obj[k] on JSON: a KeyError becomes yt-dlp's extractor error for `id`, or with no id the bare KeyError.
local function key(obj, k, id)
  if not is_dict(obj) or obj[k] == nil then
    if id == nil then mmrl.fail("'" .. k .. "'", nil, { bare = true }) end
    -- The link has no id group, so yt-dlp's error names no id (`id` false).
    mmrl.fail((id and (id .. ": ") or "") .. "An extractor error has occurred. (caused by KeyError('" .. k .. "'))", nil,
      { expected = false, bare = true })
  end
  return obj[k]
end

local function get(obj, k) if not is_dict(obj) then return nil end return nonnull(obj[k]) end

local function str(v) if type(v) == "string" then return v end return nil end

-- _download_json: the API's JSON, fatal.
local function download_json(url, id, opts)
  mmrl.report(id .. ": Downloading JSON metadata")
  local o = { require_ok = true, note = "Unable to download JSON metadata", video_id = id }
  for k, v in pairs(opts or {}) do o[k] = v end
  local body = mmrl.fetch(url, o).body
  return mmrl.parse_json(body, id)
end


local function py_str(v)
  if v == mmrl.null then return "None" end
  if v == true then return "True" end
  if v == false then return "False" end
  if math.type(v) == "integer" then return tostring(v) end
  if type(v) == "number" then return mmrl.str_or_none(v) end
  if type(v) == "table" then return nil end
  return tostring(v)
end

local function is_list(x) return type(x) == "table" and x ~= mmrl.null and (next(x) == nil or #x > 0) end

-- _extract_m3u8_formats_and_subtitles: the HLS playlist's formats and subtitles. `fatal` false keeps going without them.
local function m3u8(url, id, opts)
  opts = opts or {}
  mmrl.report(id .. ": Downloading m3u8 information")
  local r = mmrl.fetch(url, { require_ok = true, fatal = opts.fatal, note = "Failed to download m3u8 information", video_id = id })
  if not r then return {}, nil end
  local media, subs = mmrl.m3u8_formats(r.body, r.url, { ext = not opts.no_ext and "mp4" or nil, id = opts.id })
  return media or {}, subs
end

-- Python's `a or b` on JSON values.
local function truthy(v)
  if v == nil or v == mmrl.null or v == false or v == 0 or v == "" then return false end
  if type(v) == "table" and next(v) == nil then return false end
  return true
end

-- _merge_subtitles: each language's tracks after the ones already there.
local function merge_subs(target, subs)
  for _, lang in ipairs(subs and mmrl.keys(subs) or {}) do
    local have = target[lang] or {}
    for _, t in ipairs(subs[lang]) do have[#have + 1] = t end
    target[lang] = have
  end
end

local function str_only(v) if type(v) == "string" then return v end end
local function int(v) return nonnull(mmrl.int_or_none(nonnull(v))) end
-- traverse_obj's ({clean_html}, filter): cleaned text, kept only when it is not empty.
local function clean(v)
  if type(v) ~= "string" then return nil end
  local c = nonnull(mmrl.clean_html(v))
  if truthy(c) then return c end
end

-- yt-dlp's parse_resolution(s, parse_fps=True).
local function parse_resolution(s)
  if type(s) ~= "string" then return {} end
  local m = mmrl.re_search([[(?<![a-zA-Z0-9])(?P<w>\d+)\s*[xX×,]\s*(?P<h>\d+)(?![a-zA-Z0-9])]], s)
  if m then return { width = tonumber(m.w), height = tonumber(m.h) } end
  local scale = 1
  m = mmrl.re_search([[(?<![a-zA-Z0-9])(?P<height>\d+)[pPiI](?P<fps>\d{2,3})?(?![a-zA-Z0-9])]], s)
  if not m then
    m = mmrl.re_search([[\b(?P<height>[48])[kK](?P<fps>\d{2,3})?\b]], s)
    scale = 540
  end
  if m then
    local res = { height = tonumber(m.height) * scale }
    if m.fps and m.fps ~= "" then res.fps = tonumber(m.fps) end
    return res
  end
  return {}
end

local function call_api(video_id, endpoint, query)
  local url = mmrl.join_nonempty({ API_BASE, video_id, endpoint }, { delim = "/" })
  if query then url = url .. "?" .. mmrl.urllib.urlencode(query) end
  return download_json(url, video_id)
end

return {
  name = "whowatch",
  key = "WhoWatch",
  hosts = { "whowatch.tv" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_type, video_id = m.type, m.id
    local live_info = call_api(video_id)
    local err_code = str_only(get(live_info, "error_code"))
    if truthy(err_code) then
      local err_msg = clean(get(live_info, "error_message"))
      mmrl.fail(mmrl.join_nonempty({ err_code, err_msg }, { delim = ": " }), video_id, { expected = false })
    end

    local live = get(live_info, "live")
    local live_status_key = str_only(get(live, "live_status"))
    local live_status = ({ DELETED = "was_live", FINISHED = "was_live", PUBLISHING = "is_live" })[live_status_key or ""]
    local user = get(live, "user")
    local user_path = str_only(get(user, "user_path"))

    local stream_info
    local playback = {}
    if video_type == "archives" then
      if live_status_key == "DELETED" then mmrl.fail("This video is no longer available", video_id, { expected = true }) end
      stream_info = call_api(video_id, "play_archive")
      playback.duration = int(get(live, "running_time"))
      playback.view_count = int(get(live_info, "archive_play_count"))
    else
      if live_status ~= "is_live" then mmrl.fail("The channel is not currently live", user_path or video_id, { expected = true }) end
      stream_info = call_api(video_id, "watch_info", { { "hls", "true" } })
      playback.concurrent_view_count = int(get(live, "view_count"))
      playback.view_count = int(get(live, "total_view_count"))
    end

    local m3u8_url = mmrl.url_or_none(get(stream_info, "hls_url"))
    if not m3u8_url then mmrl.fail("Unable to extract m3u8 URL", video_id, { expected = false }) end
    local formats = m3u8(m3u8_url, video_id)
    local from_start = mmrl.live_from_start()
    for _, f in ipairs(formats) do
      for k, v in pairs(parse_resolution(f.url)) do f[k] = v end
      -- --live-from-start: ffmpeg reads the playlist from its first segment.
      if from_start then
        f.ffmpeg_args = { "-live_start_index", "0" }
        f.is_from_start = true
      end
    end

    local result = {
      id = video_id,
      comment_count = int(get(live_info, "comment_count")),
      media = formats,
      live_status = live_status,
      uploader_url = "https://whowatch.tv/profile/" .. (user_path or "None"),
    }
    for k, v in pairs(playback) do result[k] = v end
    if is_dict(live) then
      result.title = clean(live.title)
      local category = clean(get(get(live, "category"), "name"))
      if category then result.categories = { category } end
      result.description = clean(live.telop)
      result.like_count = int(get(get(live, "nice_info"), "total_count"))
      result.thumbnail = mmrl.url_or_none(nonnull(live.latest_thumbnail_url))
      result.timestamp = nonnull(mmrl.int_or_none(nonnull(live.started_at), 1000))
    end
    if is_dict(user) then
      result.uploader = clean(user.name)
      local account = str_only(user.account_name)
      if truthy(account) then result.uploader_id = account end
    end
    return result
  end,
}
