-- Melon music videos (vod.melon.com/video/detail2.htm?mvId=<id>): the video's HLS stream and details from Melon's player
-- and streaming JSON, as yt-dlp's MelonVODIE reads them.

local VALID = { [[https?://vod\.melon\.com/video/detail2\.html?\?.*?mvId=(?P<id>[0-9]+)]] }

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

-- Python's s[:n] on a string.
local function utf8_prefix(s, n)
  local stop = utf8.offset(s, n + 1)
  if stop == nil then return s end
  return s:sub(1, stop - 1)
end

return {
  name = "MelonVOD",
  hosts = { "vod.melon.com" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    local function json(base, query, note)
      mmrl.report(video_id .. ": " .. note)
      local body = mmrl.fetch(base .. "?" .. mmrl.urllib.urlencode(query),
        { require_ok = true, note = "Unable to download JSON metadata", video_id = video_id }).body
      return mmrl.parse_json(body, video_id)
    end
    local play_info = json("http://vod.melon.com/video/playerInfo.json", { { "mvId", video_id } },
      "Downloading player info JSON")
    local title = key(key(play_info, "mvInfo", video_id), "MVTITLE", video_id)
    local info = json("http://vod.melon.com/delivery/streamingInfo.json",
      { { "contsId", video_id }, { "contsType", "VIDEO" } }, "Downloading streaming info JSON")
    local stream_info = key(info, "streamingInfo", video_id)
    local media = m3u8(key(stream_info, "encUrl", video_id), video_id, { id = "hls" })

    local artist
    local artist_list = get(play_info, "artistList")
    if is_list(artist_list) then
      local names = {}
      for _, a in ipairs(artist_list) do
        local n = get(a, "ARTISTNAMEWEBLIST")
        if truthy(n) then names[#names + 1] = py_str(n) end
      end
      artist = table.concat(names, ", ")
    end

    local open_dt = get(stream_info, "mvSvcOpenDt")
    if open_dt == nil and not (is_dict(stream_info) and stream_info.mvSvcOpenDt == mmrl.null) then open_dt = "" end
    if open_dt == nil then mmrl.fail("'NoneType' object is not subscriptable", nil, { bare = true }) end
    local upload_date = type(open_dt) == "string" and utf8_prefix(open_dt, 8) or nil
    if upload_date == "" then upload_date = nil end

    return {
      id = video_id,
      title = title,
      artist = artist,
      thumbnail = nonnull(mmrl.urljoin(get(info, "staticDomain"), get(stream_info, "imgPath"))),
      upload_date = upload_date,
      duration = nonnull(mmrl.int_or_none(get(stream_info, "playTime"))),
      media = media,
    }
  end,
}
