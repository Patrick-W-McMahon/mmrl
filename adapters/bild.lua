-- Bild.de videos (bild.de/.../<name>-<id>.bild.html): the clip's MP4 and HLS sources from the JSON Bild serves
-- beside the page, as yt-dlp's BildIE reads them.

local VALID = { [[https?://(?:www\.)?bild\.de/(?:[^/]+/)+(?P<display_id>[^/]+)-(?P<id>\d+)(?:,auto=true)?\.bild\.html]] }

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
  name = "Bild",
  hosts = { "bild.de", "www.bild.de" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    -- url.split('.bild.html')[0]: the address up to the first ".bild.html".
    local cut = url:find(".bild.html", 1, true)
    local data = download_json(url:sub(1, cut - 1) .. ",view=json.bild.html", video_id)

    local media = {}
    local clips = get(data, "clipList")
    local srces = is_list(clips) and get(clips[1], "srces")
    if is_list(srces) then
      for _, src in ipairs(srces) do
        if is_dict(src) and truthy(src.src) then
          local t = get(src, "type")
          if t == "application/x-mpegURL" then
            for _, f in ipairs((m3u8(src.src, video_id, { fatal = false, id = "hls" }))) do media[#media + 1] = f end
          elseif t == "video/mp4" then
            media[#media + 1] = { url = src.src, format_id = "http-mp4", kind = "video" }
          else
            mmrl.warn('Skipping unsupported format type: "' .. py_str(src.type == nil and mmrl.null or src.type) .. '"')
          end
        end
      end
    end

    local title = key(data, "title", video_id)
    local description = get(data, "description")
    return {
      id = video_id,
      title = mmrl.strip_or_none(mmrl.html_unescape(title)),
      description = type(description) == "string" and mmrl.html_unescape(description) or nil,
      media = media,
      thumbnail = get(data, "poster"),
      duration = nonnull(mmrl.int_or_none(get(data, "durationSec"))),
    }
  end,
}
