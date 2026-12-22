-- Flickr (flickr.com): videos from Flickr's REST API, with the site's own API key, as yt-dlp's
-- FlickrIE reads them.

local VALID = [[https?://(?:www\.|secure\.)?flickr\.com/photos/[\w\-_@]+/(?P<id>\d+)]]
local API_BASE_URL = "https://api.flickr.com/services/rest?"

-- https://help.yahoo.com/kb/flickr/SLN25525.html
local LICENSES = {
  ["0"] = "All Rights Reserved",
  ["1"] = "Attribution-NonCommercial-ShareAlike",
  ["2"] = "Attribution-NonCommercial",
  ["3"] = "Attribution-NonCommercial-NoDerivs",
  ["4"] = "Attribution",
  ["5"] = "Attribution-ShareAlike",
  ["6"] = "Attribution-NoDerivs",
  ["7"] = "No known copyright restrictions",
  ["8"] = "United States government work",
  ["9"] = "Public Domain Dedication (CC0)",
  ["10"] = "Public Domain Work",
}

local function is_table(x) return type(x) == "table" and x ~= mmrl.null end

-- A value that is there, or nothing for a missing key or JSON null.
local function val(x)
  if x == mmrl.null then return nil end
  return x
end

-- dict.get(key, {}): the table under key, or an empty one.
local function sub(t, key)
  local v = is_table(t) and t[key] or nil
  if v == nil then return {} end
  return v
end

-- d[key] in Python: a missing key ends discovery with yt-dlp's KeyError.
local function key(t, k, id)
  local v = is_table(t) and t[k] or nil
  if v == nil then
    mmrl.fail(id .. ": An extractor error has occurred. (caused by KeyError('" .. k .. "'))", nil,
      { expected = false, bare = true })
  end
  return v
end

-- Python's str() of a JSON value.
local function py_str(v)
  if v == nil or v == mmrl.null then return "None" end
  if v == true then return "True" end
  if v == false then return "False" end
  if math.type(v) == "float" then
    if v == math.floor(v) and math.abs(v) < 1e16 then return string.format("%.1f", v) end
    return tostring(v)
  end
  return tostring(v)
end

local function download_json(url, id, note)
  mmrl.report(id .. ": " .. note)
  local r = mmrl.fetch(url, { require_ok = true, note = "Unable to download JSON metadata", video_id = id })
  return mmrl.parse_json(r.body, id)
end

local function call_api(method, video_id, api_key, note, secret)
  local query = {
    { "photo_id", video_id },
    { "method", "flickr." .. method },
    { "api_key", py_str(api_key) },
    { "format", "json" },
    { "nojsoncallback", "1" },
  }
  if secret ~= nil and secret ~= mmrl.null and secret ~= "" and secret ~= false and secret ~= 0 then
    query[#query + 1] = { "secret", py_str(secret) }
  end
  local data = download_json(API_BASE_URL .. mmrl.urllib.urlencode(query), video_id, note)
  if key(data, "stat", video_id) ~= "ok" then
    mmrl.fail(py_str(key(data, "message", video_id)), video_id, { expected = false })
  end
  return data
end

return {
  name = "Flickr",
  hosts = { "flickr.com", "www.flickr.com", "secure.flickr.com" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local video_id = m.id

    local api_key = key(download_json("https://www.flickr.com/hermes_error_beacon.gne", video_id,
      "Downloading api key"), "site_key", video_id)

    local video_info = key(call_api("photos.getInfo", video_id, api_key, "Downloading video info"), "photo", video_id)
    if key(video_info, "media", video_id) ~= "video" then
      mmrl.fail("not a video", video_id)
    end

    local streams = key(call_api("video.getStreamInfo", video_id, api_key, "Downloading streams info",
      key(video_info, "secret", video_id)), "streams", video_id)

    local preference = mmrl.qualities({ "288p", "iphone_wifi", "100", "300", "700", "360p", "appletv", "720p", "1080p", "orig" })

    local formats = {}
    local list = key(streams, "stream", video_id)
    for _, stream in ipairs(is_table(list) and list or {}) do
      local stream_type = py_str(is_table(stream) and stream.type or nil)
      formats[#formats + 1] = {
        format_id = stream_type,
        url = key(stream, "_content", video_id),
        quality = preference(stream_type),
        kind = "video",
      }
    end

    local owner = sub(video_info, "owner")
    local uploader_id = val(owner.nsid)
    local uploader_path = val(owner.path_alias)
    if uploader_path == nil or uploader_path == "" or uploader_path == false then uploader_path = uploader_id end
    local uploader_url = mmrl.format_field(uploader_path, nil, "https://www.flickr.com/photos/%s/")

    local tags = {}
    local tag_list = sub(sub(video_info, "tags"), "tag")
    for _, tag in ipairs(is_table(tag_list) and tag_list or {}) do
      -- yt-dlp keeps None for a tag with no text; mmrl's tags hold text only, so such a tag is left out.
      local text = is_table(tag) and val(tag._content) or nil
      if type(text) == "string" then tags[#tags + 1] = text end
    end

    local title = key(key(video_info, "title", video_id), "_content", video_id)
    local license = video_info.license
    return {
      id = video_id,
      title = title,
      description = val(sub(video_info, "description")._content),
      media = formats,
      timestamp = mmrl.int_or_none(val(video_info.dateuploaded)),
      duration = mmrl.int_or_none(val(sub(video_info, "video").duration)),
      uploader_id = uploader_id,
      uploader = val(owner.realname),
      uploader_url = uploader_url,
      comment_count = mmrl.int_or_none(val(sub(video_info, "comments")._content)),
      view_count = mmrl.int_or_none(val(video_info.views)),
      tags = tags,
      license = type(license) == "string" and LICENSES[license] or nil,
    }
  end,
}
