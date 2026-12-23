-- Graspop festival videos (vod.graspop.be/<lang>/<id>/): the HLS stream Proximus's video centre gives, as yt-dlp's
-- GraspopIE reads it.

local VALID = { [[https?://vod\.graspop\.be/[a-z]{2}/(?P<id>\d+)/]] }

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
local function download_json(url, id)
  mmrl.report(id .. ": Downloading JSON metadata")
  local body = mmrl.fetch(url, { require_ok = true, note = "Unable to download JSON metadata", video_id = id }).body
  return mmrl.parse_json(body, id)
end

-- _extract_m3u8_formats(url, id, 'mp4'): the HLS playlist's formats; a playlist that does not download ends it.
local function m3u8_formats(url, id)
  mmrl.report(id .. ": Downloading m3u8 information")
  local r = mmrl.fetch(url, { require_ok = true, note = "Failed to download m3u8 information", video_id = id })
  local media = mmrl.m3u8_formats(r.body, r.url, { ext = "mp4" })
  return media or {}
end

return {
  name = "Graspop",
  hosts = { "vod.graspop.be" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    local metadata = download_json("https://tv.proximus.be/MWC/videocenter/festivals/" .. video_id .. "/stream", video_id)
    local asset = key(key(metadata, "source", video_id), "assetUri", video_id)
    -- update_url(scheme='http'): the manifest is asked for over plain HTTP, as yt-dlp does for the site's certificate.
    local m3u8_url = mmrl.re_sub([[^[^:/?#]*:]], "http:", asset, 1)
    local poster = get(get(metadata, "source"), "poster")
    return {
      id = video_id,
      media = m3u8_formats(m3u8_url, video_id),
      title = str(get(metadata, "name")),
      thumbnail = type(poster) == "string" and nonnull(mmrl.url_or_none(poster)) or nil,
    }
  end,
}
