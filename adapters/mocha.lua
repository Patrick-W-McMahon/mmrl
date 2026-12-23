-- Mocha videos (video.mocha.com.vn/<slug>): the video's MP4 files and HLS streams from Mocha's video API, as yt-dlp's
-- MochaVideoIE reads them.

local VALID = { [[https?://video\.mocha\.com\.vn/(?P<video_slug>[\w-]+)]] }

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

local function type_name(v)
  if v == nil or v == mmrl.null then return "NoneType" end
  if type(v) == "boolean" then return "bool" end
  if math.type(v) == "integer" then return "int" end
  if type(v) == "number" then return "float" end
  if type(v) == "string" then return "str" end
  if is_list(v) then return "list" end
  return "dict"
end

return {
  name = "MochaVideo",
  hosts = { "video.mocha.com.vn" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_slug = m.video_slug
    local api = "http://apivideo.mocha.com.vn:8081/onMediaBackendBiz/mochavideo/getVideoDetail?"
      .. mmrl.urllib.urlencode({ { "url", url }, { "token", "" } })
    local data = download_json(api, video_slug)
    local json = key(key(data, "data", false), "videoDetail", false)
    local video_id = py_str(key(json, "id", false))

    local urls = {}
    local list = get(json, "list_resolution")
    if truthy(list) then
      if not is_list(list) then
        mmrl.fail('can only concatenate ' .. type_name(list) .. ' (not "list") to ' .. type_name(list), nil, { bare = true })
      end
      for _, v in ipairs(list) do urls[#urls + 1] = v end
    end
    local original = json.original_path
    if original == nil then original = mmrl.null end
    urls[#urls + 1] = original

    local media, subtitles = {}, mmrl.ordered()
    for _, video in ipairs(urls) do
      if type(video) == "string" then
        media[#media + 1] = { kind = "video", url = video, ext = "mp4" }
      else
        if not is_dict(video) then
          mmrl.fail("'" .. type_name(video) .. "' object has no attribute 'get'", nil, { bare = true })
        end
        local fmts, subs = m3u8(nonnull(video.video_path), video_id)
        for _, f in ipairs(fmts) do media[#media + 1] = f end
        merge_subs(subtitles, subs)
      end
    end

    local channel = get(get(json, "channels"), "0")
    local categories = {}
    local cats = get(json, "categories")
    local items = {}
    if is_list(cats) then items = cats elseif is_dict(cats) then for _, k in ipairs(mmrl.keys(cats)) do items[#items + 1] = cats[k] end end
    for _, c in ipairs(items) do
      local n = get(c, "categoryname")
      if n ~= nil then categories[#categories + 1] = n end
    end
    local slug = get(json, "slug")
    return {
      id = video_id,
      display_id = truthy(slug) and slug or video_slug,
      title = get(json, "name"),
      media = media,
      subtitles = subtitles,
      description = get(json, "description"),
      duration = get(json, "durationS"),
      view_count = get(json, "total_view"),
      like_count = get(json, "total_like"),
      dislike_count = get(json, "total_unlike"),
      thumbnail = get(json, "image_path_thumb"),
      timestamp = nonnull(mmrl.int_or_none(get(json, "publish_time"), 1000)),
      is_live = get(json, "isLive"),
      channel = get(channel, "name"),
      -- mmrl keeps a channel id as text, so a number from the API is written out as one.
      channel_id = get(channel, "id") ~= nil and py_str(get(channel, "id")) or nil,
      channel_follower_count = get(channel, "numfollow"),
      categories = categories,
      comment_count = get(json, "total_comment"),
    }
  end,
}
