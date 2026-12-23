-- KommuneTV council meetings (<town>.kommunetv.no/archive/<id>): the HLS stream KommuneTV's API names, as yt-dlp's
-- KommunetvIE reads it.

local VALID = { [[https?://\w+\.kommunetv\.no/archive/(?P<id>\w+)]] }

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

-- Python's list[i] on JSON: an IndexError, which yt-dlp shows bare.
local function index(list, i, id)
  if type(list) ~= "table" or list == mmrl.null or (next(list) ~= nil and #list == 0) or list[i + 1] == nil then
    mmrl.fail("list index out of range", nil, { bare = true })
  end
  return list[i + 1]
end

return {
  name = "Kommunetv",
  hosts = { "*.kommunetv.no" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    local data = download_json("https://oslo.kommunetv.no/api/streams?streamType=1&id=" .. video_id, video_id,
      { headers = { Accept = "application/json" } })
    local title = key(key(data, "stream", video_id), "title", video_id)
    local file = key(index(key(index(key(data, "playlist", video_id), 0, video_id), "playlist", video_id), 0, video_id), "file", video_id)
    -- update_url(query=None, fragment=None): the address without its query and fragment.
    local stream = mmrl.re_sub([[[?#].*$]], "", file, 1)
    local media = m3u8(stream, video_id, { fatal = false, id = "hls" })
    return { id = video_id, media = media, title = title }
  end,
}
