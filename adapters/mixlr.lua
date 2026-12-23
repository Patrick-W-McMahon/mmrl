-- Mixlr live events (<channel>.mixlr.com/events/<n>): the event's progressive stream, checked with a HEAD request,
-- and its details from Mixlr's API, as yt-dlp's MixlrIE reads them.

local VALID = { [[https?://(?:www\.)?(?P<username>[\w-]+)\.mixlr\.com/events/(?P<id>\d+)]] }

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

local function str_only(v) if type(v) == "string" then return v end end
local function iso(v) if type(v) == "string" then return nonnull(mmrl.parse_iso8601(v)) end end
local function int(v) return nonnull(mmrl.int_or_none(nonnull(v))) end
local function index(v, i) if is_list(v) then return v[i] end end

return {
  name = "Mixlr",
  hosts = { "*.mixlr.com" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local username, event_id = m.username, m.id
    local info = download_json("https://api.mixlr.com/v3/channels/" .. username .. "/events/" .. event_id, event_id)
    local first = get(index(get(info, "included"), 1), "attributes")
    local data = get(get(info, "data"), "attributes")

    local media = {}
    local format_url = mmrl.url_or_none(get(first, "progressive_stream_url"))
    if format_url then
      mmrl.report(event_id .. ": Checking stream")
      local r = mmrl.fetch(format_url, { method = "HEAD", fatal = false, note = "Unable to download webpage", video_id = event_id })
      if r and r.status == 200 then
        local ext = mmrl.urlhandle_detect_ext(r)
        if ext == "octet-stream" then
          mmrl.warn("The server did not return a valid file extension for the stream URL. "
            .. "Assuming an mp3 stream; postprocessing may fail if this is incorrect")
          ext = "mp3"
        end
        media[1] = { kind = "audio", url = format_url, ext = ext, vcodec = "none" }
      end
    end

    local release = str_only(get(data, "starts_at"))
    if #media == 0 and truthy(release) then
      mmrl.raise_no_formats("This event will start at " .. release, event_id, { expected = true })
    end

    local result = { id = event_id, uploader = username, media = media, release_timestamp = release and iso(release) or nil }
    local function put(k, v) if v ~= nil then result[k] = v end end
    if is_dict(first) then
      put("title", str_only(first.title))
      put("timestamp", iso(first.started_at))
      put("concurrent_view_count", int(first.concurrent_view_count))
      put("like_count", int(first.heart_count))
      if type(first.live) == "boolean" then result.is_live = first.live end
    end
    if is_dict(data) then
      put("title", str_only(data.title))
      put("description", str_only(data.description))
      put("timestamp", iso(data.started_at))
      put("concurrent_view_count", int(data.concurrent_view_count))
      put("like_count", int(data.heart_count))
      put("thumbnail", mmrl.url_or_none(nonnull(data.artwork_url)))
      put("uploader_id", str_only(data.broadcaster_id))
    end
    return result
  end,
}
