-- GoodGame streams (goodgame.ru/<channel>): the channel's live HLS stream and details from GoodGame's API, as yt-dlp's
-- GoodGameIE reads them.

local VALID = { [[https?://goodgame\.ru/(?!channel/)(?P<id>[\w.*-]+)]] }

local function is_dict(x) return type(x) == "table" and x ~= mmrl.null and (next(x) == nil or #x == 0) end

local function nonnull(v) if v == mmrl.null then return nil end return v end

-- Python's obj[k] on JSON: a KeyError becomes yt-dlp's extractor error for `id`, or with no id the bare KeyError.
local function key(obj, k, id)
  if not is_dict(obj) or obj[k] == nil then
    if id == nil then mmrl.fail("'" .. k .. "'", nil, { bare = true }) end
    mmrl.fail(id .. ": An extractor error has occurred. (caused by KeyError('" .. k .. "'))", nil,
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
  local media, subs = mmrl.m3u8_formats(r.body, r.url, { ext = "mp4", id = opts.id })
  return media or {}, subs
end

-- Python's `a or b` on JSON values.
local function truthy(v)
  if v == nil or v == mmrl.null or v == false or v == 0 or v == "" then return false end
  if type(v) == "table" and next(v) == nil then return false end
  return true
end

return {
  name = "goodgame:stream",
  key = "GoodGame",
  hosts = { "goodgame.ru" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local channel_name = m.id
    local response = download_json("https://goodgame.ru/api/4/users/" .. channel_name .. "/stream", channel_name)
    local player_id = key(response, "streamkey", channel_name)

    -- Offline, yt-dlp keeps its empty formats and subtitles.
    local media, subtitles = {}, mmrl.ordered()
    if truthy(get(response, "status")) then
      mmrl.report(channel_name .. ": Downloading m3u8 information")
      local r = mmrl.fetch("https://hls.goodgame.ru/manifest/" .. py_str(player_id) .. "_master.m3u8",
        { require_ok = true, note = "Failed to download m3u8 information", video_id = channel_name })
      local f, s = mmrl.m3u8_formats(r.body, r.url, { ext = "mp4", live = true })
      media, subtitles = f or {}, s
    else
      mmrl.raise_no_formats("User is offline", channel_name, { expected = true })
    end

    local streamer = get(response, "streamer")
    local link, preview = str(get(response, "link")), str(get(response, "preview"))
    preview = preview and nonnull(mmrl.url_or_none(preview))
    local id, sid = get(response, "id"), get(streamer, "id")
    return {
      id = player_id,
      media = media,
      subtitles = subtitles,
      is_live = #media > 0,
      title = str(get(response, "title")),
      channel = str(get(response, "channelkey")),
      channel_id = id ~= nil and nonnull(mmrl.str_or_none(id)) or nil,
      channel_url = link and nonnull(mmrl.url_or_none(link)) or nil,
      uploader = str(get(streamer, "username")),
      uploader_id = sid ~= nil and nonnull(mmrl.str_or_none(sid)) or nil,
      thumbnail = preview and mmrl.proto_relative_url(preview) or nil,
      concurrent_view_count = nonnull(mmrl.int_or_none(get(response, "viewers"))),
      channel_follower_count = nonnull(mmrl.int_or_none(get(response, "followers"))),
      age_limit = get(response, "adult") == true and 18 or nil,
    }
  end,
}
