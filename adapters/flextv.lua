-- TTingLive live channels (ttinglive.com/channels/<id>/live, once flextv.co.kr): the channel's live streams from the
-- TTingLive API, as yt-dlp's FlexTVIE reads them. The API answers 400 when the channel is not live.

local VALID = { [[https?://(?:www\.)?(?:ttinglive\.com|flextv\.co\.kr)/channels/(?P<id>\d+)/live]] }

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

-- yt-dlp's parse_resolution.

-- _merge_subtitles: each language's tracks after the ones already there.
local function merge_subs(target, subs)
  for _, lang in ipairs(subs and mmrl.keys(subs) or {}) do
    local have = target[lang] or {}
    for _, t in ipairs(subs[lang]) do have[#have + 1] = t end
    target[lang] = have
  end
end

-- _extract_m3u8_formats with live=True and fatal=False, m3u8_id "ivs".
local function m3u8_live(url, id)
  mmrl.report(id .. ": Downloading m3u8 information")
  local r = mmrl.fetch(url, { require_ok = true, fatal = false, note = "Failed to download m3u8 information", video_id = id })
  if not r then return {} end
  return mmrl.m3u8_formats(r.body, r.url, { ext = "mp4", id = "ivs", live = true }) or {}
end

return {
  name = "ttinglive",
  key = "FlexTV",
  hosts = { "ttinglive.com", "www.ttinglive.com", "flextv.co.kr", "www.flextv.co.kr" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local channel_id = m.id
    mmrl.report(channel_id .. ": Downloading JSON metadata")
    local r = mmrl.fetch("https://api.ttinglive.com/api/channels/" .. channel_id .. "/stream?" ..
      mmrl.urllib.urlencode({ { "option", "all" } }))
    if r.status < 200 or r.status > 299 then
      if r.status == 400 then mmrl.fail("The channel is not currently live", channel_id, { expected = true }) end
      return mmrl.http_error(r, { note = "Unable to download JSON metadata", video_id = channel_id })
    end
    local stream_data = mmrl.parse_json(r.body, channel_id)

    local media = {}
    local sources = get(stream_data, "sources")
    for _, stream in ipairs(is_list(sources) and sources or {}) do
      if is_dict(stream) then
        local surl = get(stream, "url")
        if get(stream, "format") == "ivs" and nonnull(mmrl.url_or_none(surl)) then
          for _, f in ipairs((m3u8_live(surl, channel_id))) do media[#media + 1] = f end
        end
        for _, format_type in ipairs({ "hls", "flv" }) do
          local list = get(get(get(stream, "urlDetail"), format_type), "resolution")
          for _, data in ipairs(is_list(list) and list or {}) do
            if is_dict(data) and nonnull(mmrl.url_or_none(get(data, "url"))) then
              local suffix = get(data, "suffixName")
              local fid = format_type
              if truthy(suffix) then fid = fid .. py_str(suffix) end
              media[#media + 1] = { kind = "video", url = data.url, format_id = fid,
                height = nonnull(mmrl.int_or_none(get(data, "resolution"))),
                ext = format_type == "hls" and "mp4" or "flv",
                protocol = format_type == "hls" and "hls" or "http", protocol_name = format_type == "flv" and "http" or nil }
            end
          end
        end
      end
    end

    local stream = get(stream_data, "stream")
    local owner = get(stream_data, "owner")
    return {
      id = channel_id,
      media = media,
      is_live = true,
      title = str(get(stream, "title")),
      timestamp = nonnull(mmrl.parse_iso8601(get(stream, "createdAt"))),
      thumbnail = nonnull(mmrl.url_or_none(get(stream_data, "thumbUrl"))),
      channel = str(get(owner, "name")),
      channel_id = nonnull(mmrl.str_or_none(get(owner, "id"))),
    }
  end,
}
