-- Israel National News articles (www.israelnationalnews.com/news/<id>): the YouTube videos embedded in the article,
-- read from the site's item API as yt-dlp's IsraelNationalNewsIE does, as a playlist for the YouTube adapter.

local VALID = { [[https?://(?:www\.)?israelnationalnews\.com/news/(?P<id>\d+)]] }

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

-- traverse_obj's `...`: a list's items or a dict's values.
local function each(v)
  if is_list(v) then return v end
  local out = {}
  if is_dict(v) then for _, k in ipairs(mmrl.keys(v)) do out[#out + 1] = v[k] end end
  return out
end

return {
  name = "IsraelNationalNews",
  hosts = { "israelnationalnews.com", "www.israelnationalnews.com" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local article_id = m.id
    local article = download_json("https://www.israelnationalnews.com/Generic/NewAPI/Item?" ..
      mmrl.urllib.urlencode({ { "type", "0" }, { "Item", article_id } }), article_id)

    local urls = {}
    for _, block in ipairs(each(get(article, "Content2"))) do
      for _, c in ipairs(each(get(block, "content"))) do
        local src = get(get(c, "attrs"), "src")
        if src ~= nil then urls[#urls + 1] = src end
      end
    end
    if #urls == 0 then mmrl.fail("This article does not have any videos", article_id, { expected = true }) end

    -- playlist_from_matches: each URL once, in the order found, for the YouTube adapter.
    local entries, seen = {}, {}
    for _, u in ipairs(urls) do
      local k = py_str(u)
      if not seen[k] then
        seen[k] = true
        entries[#entries + 1] = { type = "url", url = k, ie = "Youtube" }
      end
    end
    return { type = "playlist", id = article_id, entries = entries }
  end,
}
