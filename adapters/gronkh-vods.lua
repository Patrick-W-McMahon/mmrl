-- Gronkh.tv's stream archive (gronkh.tv/vods/streams): every stream, 25 to a page, from Gronkh's search API as a
-- playlist of Gronkh streams, as yt-dlp's GronkhVodsIE reads them with an OnDemandPagedList.

local VALID = { [[https?://(?:www\.)?gronkh\.tv/vods/streams/?(?:#|$)]] }

local PER_PAGE = 25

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

-- OnDemandPagedList: a page with fewer than PER_PAGE streams is the last.
local function list_page(page)
  mmrl.report("vods: Downloading stream video page " .. (page + 1))
  local q = mmrl.urllib.urlencode({ { "offset", PER_PAGE * page }, { "first", PER_PAGE } })
  local data = mmrl.parse_json(mmrl.fetch("https://api.gronkh.tv/v1/search?" .. q,
    { require_ok = true, note = "Unable to download JSON metadata", video_id = "vods" }).body, "vods")
  local entries = {}
  for _, item in ipairs(each(get(get(data, "results"), "videos"))) do
    local episode = py_str(key(item, "episode"))
    entries[#entries + 1] = { type = "url", url = "https://gronkh.tv/watch/stream/" .. episode, ie = "Gronkh",
      id = episode, title = get(item, "title") }
  end
  local result = { type = "playlist", entries = entries }
  if #entries >= PER_PAGE then result.next_page = tostring(page + 1) end
  return result
end

return {
  name = "gronkh:vods",
  key = "GronkhVods",
  hosts = { "gronkh.tv", "www.gronkh.tv" },
  urls = VALID,

  extract = function(url)
    if not mmrl.re_match(VALID[1], url) then return nil end
    -- yt-dlp reads even the first page only once the playlist is announced.
    return { type = "playlist", id = "vods", next_page = "0" }
  end,

  page = function(token) return list_page(tonumber(token)) end,
}
