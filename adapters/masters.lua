-- Masters Tournament videos (masters.com/en_US/watch/<date>/<id>): the HLS stream and pictures the site's content
-- API gives, as yt-dlp's MastersIE reads them.

local VALID = { [[https?://(?:www\.)?masters\.com/en_US/watch/(?P<date>\d{4}-\d{2}-\d{2})/(?P<id>\d+)]] }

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


return {
  name = "Masters",
  hosts = { "masters.com", "www.masters.com" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    local content = download_json("https://www.masters.com/relatedcontent/rest/v2/masters_v1/en/content/masters_v1_"
      .. video_id .. "_en", video_id)
    local media, subtitles = m3u8(get(get(content, "media"), "m3u8"), video_id)

    local thumbnails = {}
    local images = get(content, "images")
    if type(images) == "table" and images ~= mmrl.null and #images > 0 and is_dict(images[1]) then
      for _, name in ipairs(mmrl.keys(images[1])) do
        thumbnails[#thumbnails + 1] = { id = name, url = images[1][name] }
      end
    end

    return {
      id = video_id,
      title = get(content, "title"),
      media = media,
      subtitles = subtitles,
      upload_date = nonnull(mmrl.unified_strdate(m.date)),
      thumbnails = thumbnails,
    }
  end,
}
