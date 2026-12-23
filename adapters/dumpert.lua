-- Dumpert videos (www.dumpert.nl/item/<n>_<hash>, /mediabase/, /embed/ or ?selectedId=): the video's files and stills
-- from Dumpert's mobile API, as yt-dlp's DumpertIE reads them.

local VALID = { [[(?P<protocol>https?)://(?:(?:www|legacy)\.)?dumpert\.nl/(?:(?:mediabase|embed|item)/|[^#]*[?&]selectedId=)(?P<id>[0-9]+[/_][0-9a-zA-Z]+)]] }

local QUALITY = mmrl.qualities({ "flv", "mobile", "tablet", "720p", "1080p" })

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

-- Python's obj[k] on JSON for a dict, a list (k a 0-based index) or None.
local function sub(obj, k, id)
  if obj == nil or obj == mmrl.null then mmrl.fail("'NoneType' object is not subscriptable", nil, { bare = true }) end
  if type(k) == "number" then
    if not is_list(obj) or obj[k + 1] == nil then mmrl.fail("list index out of range", nil, { bare = true }) end
    return obj[k + 1]
  end
  return key(obj, k, id)
end

-- Iterating a JSON list (a dict gives its keys, as in Python).
local function each_list(v)
  if is_list(v) then return v end
  if is_dict(v) then return mmrl.keys(v) end
  mmrl.fail("'" .. (v == nil and "NoneType" or type(v) == "number" and "int" or type(v) == "boolean" and "bool" or "str") .. "' object is not iterable", nil, { bare = true })
end

return {
  name = "Dumpert",
  hosts = { "dumpert.nl", "www.dumpert.nl", "legacy.dumpert.nl" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local temp_id = m.id
    local video_id = temp_id:gsub("_", "/")
    local info = download_json("http://api-live.dumpert.nl/mobile_api/json/info/" .. video_id:gsub("/", "_"), video_id)
    local item = sub(sub(info, "items", temp_id), 0)
    local title = sub(item, "title", temp_id)
    local media
    for _, mm in ipairs(each_list(sub(item, "media", temp_id))) do
      if get(mm, "mediatype") == "VIDEO" then media = mm break end
    end
    if not media then
      mmrl.fail(temp_id .. ": An extractor error has occurred. (caused by StopIteration())", nil, { expected = false, bare = true })
    end

    local formats = {}
    local variants = get(media, "variants") or {}
    for _, variant in ipairs(is_list(variants) and variants or {}) do
      local uri = get(variant, "uri")
      if truthy(uri) then
        local version = get(variant, "version")
        local preference = QUALITY(version)
        if mmrl.determine_ext(uri) == "m3u8" then
          for _, f in ipairs((m3u8(uri, video_id, { id = version }))) do
            f.quality = preference
            formats[#formats + 1] = f
          end
        else
          formats[#formats + 1] = { kind = "video", url = uri, format_id = version, quality = preference }
        end
      end
    end

    local thumbnails = {}
    local stills = get(item, "stills")
    if not truthy(stills) then stills = {} end
    for _, t in ipairs({ "thumb", "still" }) do
      for _, sfx in ipairs({ "", "-medium", "-large" }) do
        local still_id = t .. sfx
        local still_url = get(stills, still_id)
        if truthy(still_url) then thumbnails[#thumbnails + 1] = { id = still_id, url = still_url } end
      end
    end

    local stats = get(item, "stats")
    if not truthy(stats) then stats = {} end
    return {
      id = video_id,
      title = title,
      description = get(item, "description"),
      thumbnails = thumbnails,
      media = formats,
      duration = nonnull(mmrl.int_or_none(get(media, "duration"))),
      like_count = nonnull(mmrl.int_or_none(get(stats, "kudos_total"))),
      view_count = nonnull(mmrl.int_or_none(get(stats, "views_total"))),
    }
  end,
}
