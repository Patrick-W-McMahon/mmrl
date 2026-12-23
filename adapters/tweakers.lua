-- Tweakers videos (tweakers.net/video/<id>): the progressive MP4 sources from Tweakers's player playlist, as
-- yt-dlp's TweakersIE reads them.

local VALID = { [[https?://tweakers\.net/video/(?P<id>\d+)]] }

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

-- Python's list[i] on JSON: an IndexError, which yt-dlp shows bare.
local function index(list, i, id)
  if type(list) ~= "table" or list == mmrl.null or (next(list) ~= nil and #list == 0) or list[i + 1] == nil then
    mmrl.fail("list index out of range", nil, { bare = true })
  end
  return list[i + 1]
end

return {
  name = "Tweakers",
  hosts = { "tweakers.net" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    local playlist = download_json("https://tweakers.net/video/s1playlist/" .. video_id .. "/1920/1080/playlist.json", video_id)
    local video = index(key(playlist, "items", video_id), 0, video_id)
    local title = key(video, "title", video_id)

    local media = {}
    local locations = get(video, "locations")
    local progressive = get(locations, "progressive")
    if is_list(progressive) then
      for _, loc in ipairs(progressive) do
        local format_id = get(loc, "label")
        local width = nonnull(mmrl.int_or_none(get(loc, "width")))
        local height = nonnull(mmrl.int_or_none(get(loc, "height")))
        local sources = get(loc, "sources")
        for _, source in ipairs(is_list(sources) and sources or {}) do
          local src = get(source, "src")
          if truthy(src) then
            local t = get(source, "type")
            local ext = type(t) == "string" and nonnull(mmrl.mimetype2ext(t)) or nil
            if not truthy(ext) then ext = mmrl.determine_ext(src) end
            media[#media + 1] = { format_id = format_id, url = src, width = width, height = height, ext = ext, kind = "video" }
          end
        end
      end
    end

    return {
      id = video_id,
      title = title,
      description = get(video, "description"),
      thumbnail = get(video, "poster"),
      duration = nonnull(mmrl.int_or_none(get(video, "duration"))),
      uploader_id = get(video, "account"),
      media = media,
    }
  end,
}
