-- Roya TV live channels (roya.tv/live-stream/<id>): the channel's live HLS stream and its name from Roya's schedule,
-- as yt-dlp's RoyaLiveIE reads them.

local VALID = { [[https?://(?:en\.)?roya\.tv/live-stream/(?P<id>\d+)]] }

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

return {
  name = "RoyaLive",
  hosts = { "roya.tv", "en.roya.tv" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local media_id = m.id
    local ticket = download_json("https://ticket.roya-tv.com/api/v5/fastchannel/" .. media_id, media_id)
    local stream_url = key(key(ticket, "data", media_id), "secured_url", media_id)

    -- The channel's title from the schedule: the first channel of the first day whose id, as text, is this one.
    local title
    mmrl.report(media_id .. ": Downloading JSON metadata")
    local r = mmrl.fetch("https://backend.roya.tv/api/v01/channels/schedule-pagination",
      { require_ok = true, fatal = false, note = "Unable to download JSON metadata", video_id = media_id })
    local schedule = r and mmrl.parse_json(r.body, media_id, { fatal = false })
    local days = get(schedule, "data")
    local channels = is_list(days) and get(days[1], "channel")
    if is_list(channels) then
      for _, c in ipairs(channels) do
        if is_dict(c) and c.id ~= nil and py_str(c.id) == media_id and type(c.title) == "string" then
          title = c.title
          break
        end
      end
    end

    mmrl.report(media_id .. ": Downloading m3u8 information")
    local pl = mmrl.fetch(stream_url, { require_ok = true, note = "Failed to download m3u8 information", video_id = media_id })
    local media = mmrl.m3u8_formats(pl.body, pl.url, { ext = "mp4", id = "hls", live = true }) or {}
    return { id = media_id, media = media, title = title, is_live = true }
  end,
}
