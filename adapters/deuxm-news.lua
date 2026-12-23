-- 2M news articles (2m.ma/<lang>/news/<name>): the article's video file and details from 2M's articles API, as yt-dlp's
-- DeuxMNewsIE reads them.

local VALID = { [[https?://(?:www\.)?2m\.ma/(?P<lang>\w+)/news/(?P<id>[^/#?]+)]] }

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

return {
  name = "DeuxMNews",
  hosts = { "2m.ma", "www.2m.ma" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local article_name, lang = m.id, m.lang
    local data = download_json("https://2m.ma/api/articlesByUrl?lang=" .. lang .. "&url=/news/" .. article_name, article_name)
    local video = sub(sub(sub(data, "response", article_name), "article", article_name), 0)
    local id = sub(video, "id", article_name)
    local media_url = sub(sub(video, "image", article_name), 0)
    return {
      id = py_str(id),
      title = get(video, "title"),
      single_format = true,
      media = { { kind = "video", url = media_url } },
      description = get(video, "content"),
      thumbnail = nonnull(mmrl.url_or_none(get(video, "cover"))),
    }
  end,
}
