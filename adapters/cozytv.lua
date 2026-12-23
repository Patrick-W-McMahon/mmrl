-- Cozy.tv replays (cozy.tv/<user>/replays/<date>): the replay's details from Cozy's API and its HLS stream, as
-- yt-dlp's CozyTVIE reads them.

local VALID = { [[https?://(?:www\.)?cozy\.tv/(?P<uploader>[^/]+)/replays/(?P<id>[^/$#&?]+)]] }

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

return {
  name = "CozyTV",
  hosts = { "cozy.tv", "www.cozy.tv" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local uploader, date = m.uploader, m.id
    local video_id = uploader .. "-" .. date
    local data = download_json("https://api.cozy.tv/cache/" .. uploader .. "/replay/" .. date, video_id)
    local media, subtitles = m3u8("https://cozycdn.foxtrotstream.xyz/replays/" .. uploader .. "/" .. date .. "/index.m3u8", video_id)
    local d = get(data, "date")
    local user = get(data, "user")
    return {
      id = video_id,
      title = get(data, "title"),
      uploader = truthy(user) and user or uploader,
      upload_date = type(d) == "string" and nonnull(mmrl.unified_strdate(d)) or nil,
      was_live = true,
      duration = get(data, "duration"),
      media = media,
      subtitles = subtitles,
    }
  end,
}
