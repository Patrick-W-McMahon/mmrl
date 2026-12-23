-- Bigo Live streams (bigo.tv/<user>): the live room's HLS stream from Bigo's studio API, as yt-dlp's BigoIE reads it.

local VALID = { [[https?://(?:www\.)?bigo\.tv/(?:[a-z]{2,}/)?(?P<id>[^/]+)]] }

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

local function py_str(v)
  if v == nil or v == mmrl.null then return "None" end
  if v == true then return "True" end
  if v == false then return "False" end
  if math.type(v) == "integer" then return tostring(v) end
  if type(v) == "number" then return mmrl.str_or_none(v) end
  return tostring(v)
end

return {
  name = "Bigo",
  hosts = { "bigo.tv", "www.bigo.tv" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local user_id = m.id
    local raw = download_json("https://ta.bigo.tv/official_website/studio/getInternalStudioInfo", user_id, {
      method = "POST", body = mmrl.urllib.urlencode({ { "siteId", user_id } }),
      headers = { Accept = "application/json", ["Content-Type"] = "application/x-www-form-urlencoded" } })
    if not is_dict(raw) then mmrl.fail("Received invalid JSON data", user_id, { expected = false }) end
    if truthy(raw.code) then
      mmrl.fail("Bigo says: " .. py_str(raw.msg) .. " (code " .. py_str(raw.code) .. ")", user_id)
    end
    local info = get(raw, "data")
    if not truthy(info) then info = {} end
    if not truthy(get(info, "alive")) then mmrl.fail("The channel is not currently live", user_id) end

    local media, subtitles = m3u8(get(info, "hls_src"), user_id)
    -- entry_protocol 'm3u8': yt-dlp hands the stream to ffmpeg.
    for _, f in ipairs(media) do f.protocol_name = "m3u8" end
    local room = get(info, "roomId")
    local topic, nick = get(info, "roomTopic"), get(info, "nick_name")
    local title = user_id
    if truthy(topic) then title = topic elseif truthy(nick) then title = nick end
    return {
      id = truthy(room) and room or user_id,
      title = title,
      media = media,
      subtitles = subtitles,
      thumbnail = get(info, "snapshot"),
      uploader = nick,
      uploader_id = user_id,
      is_live = true,
    }
  end,
}
