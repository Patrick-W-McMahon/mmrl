-- Livestreamfails clips (livestreamfails.com/clip/<id>, /post/<id>): the clip's video from its API, as yt-dlp's
-- LivestreamfailsIE reads it.

local VALID = { [[https?://(?:www\.)?livestreamfails\.com/(?:clip|post)/(?P<id>[0-9]+)]] }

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

-- Python's str() of a JSON value, as an f-string or `%s` writes it.
local function py_str(v)
  if v == mmrl.null then return "None" end
  if v == true then return "True" end
  if v == false then return "False" end
  if math.type(v) == "integer" then return tostring(v) end
  if type(v) == "number" then return mmrl.str_or_none(v) end
  return tostring(v)
end

local function get(obj, k) if not is_dict(obj) then return nil end return nonnull(obj[k]) end

local function str(v) if type(v) == "string" then return v end return nil end

-- _download_json: the API's JSON, fatal.
local function download_json(url, id)
  mmrl.report(id .. ": Downloading JSON metadata")
  local body = mmrl.fetch(url, { require_ok = true, note = "Unable to download JSON metadata", video_id = id }).body
  return mmrl.parse_json(body, id)
end

return {
  name = "Livestreamfails",
  hosts = { "livestreamfails.com", "www.livestreamfails.com" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    local api = download_json("https://api.livestreamfails.com/clip/" .. video_id, video_id)
    local created = get(api, "createdAt")
    local timestamp = type(created) == "string" and nonnull(mmrl.unified_timestamp(created)) or nil
    local video = key(api, "videoId", video_id)
    -- format_field: "" when the picture is missing.
    local image = get(api, "imageId")
    local thumbnail = ""
    if image ~= nil and image ~= "" then
      thumbnail = "https://livestreamfails-image-prod.b-cdn.net/image/" .. py_str(image)
    end
    local streamer = get(api, "streamer")
    return {
      id = video_id,
      display_id = get(api, "sourceId"),
      timestamp = timestamp,
      title = get(api, "label"),
      creator = get(streamer, "label"),
      thumbnail = thumbnail,
      single_format = true,
      media = { { url = "https://livestreamfails-video-prod.b-cdn.net/video/" .. py_str(video), kind = "video" } },
    }
  end,
}
