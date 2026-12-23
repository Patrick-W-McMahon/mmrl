-- Zhihu videos (www.zhihu.com/zvideo/<id>): the video's files and details from Zhihu's API, as yt-dlp's ZhihuIE reads
-- them.

local VALID = { [[https?://(?:www\.)?zhihu\.com/zvideo/(?P<id>[0-9]+)]] }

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
-- Python's `a or b` on JSON values.
local function truthy(v)
  if v == nil or v == mmrl.null or v == false or v == 0 or v == "" then return false end
  if type(v) == "table" and next(v) == nil then return false end
  return true
end

-- yt-dlp's parse_resolution.

local function or_empty(v) if truthy(v) then return v end return {} end

return {
  name = "Zhihu",
  hosts = { "zhihu.com", "www.zhihu.com" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    local zvideo = download_json("https://www.zhihu.com/api/v4/zvideos/" .. video_id, video_id)
    local title = key(zvideo, "title", video_id)
    local video = or_empty(get(zvideo, "video"))

    local media = {}
    local playlist = or_empty(get(video, "playlist"))
    for _, format_id in ipairs(is_dict(playlist) and mmrl.keys(playlist) or {}) do
      local q = playlist[format_id]
      local play_url = get(q, "url")
      if not truthy(play_url) then play_url = get(q, "play_url") end
      if truthy(play_url) then
        media[#media + 1] = { kind = "video", url = play_url, format_id = format_id,
          asr = nonnull(mmrl.int_or_none(get(q, "sample_rate"))), filesize = nonnull(mmrl.int_or_none(get(q, "size"))),
          fps = nonnull(mmrl.int_or_none(get(q, "fps"))), height = nonnull(mmrl.int_or_none(get(q, "height"))),
          bitrate_kbps = nonnull(mmrl.float_or_none(get(q, "bitrate"))), width = nonnull(mmrl.int_or_none(get(q, "width"))) }
      end
    end

    local author = or_empty(get(zvideo, "author"))
    local url_token = get(author, "url_token")
    local thumbnail = get(video, "thumbnail")
    if not truthy(thumbnail) then thumbnail = get(zvideo, "image_url") end
    local uploader_id = get(author, "id")
    return {
      id = video_id,
      title = title,
      media = media,
      thumbnail = thumbnail,
      uploader = get(author, "name"),
      timestamp = nonnull(mmrl.int_or_none(get(zvideo, "published_at"))),
      uploader_id = uploader_id ~= nil and py_str(uploader_id) or nil,
      uploader_url = (url_token ~= nil and url_token ~= "") and ("https://www.zhihu.com/people/" .. py_str(url_token)) or "",
      duration = nonnull(mmrl.float_or_none(get(video, "duration"))),
      view_count = nonnull(mmrl.int_or_none(get(zvideo, "play_count"))),
      like_count = nonnull(mmrl.int_or_none(get(zvideo, "liked_count"))),
      comment_count = nonnull(mmrl.int_or_none(get(zvideo, "comment_count"))),
    }
  end,
}
