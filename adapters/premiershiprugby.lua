-- Premiership Rugby videos (www.premiershiprugby.com/watch/<slug>): the article's HLS video from InCrowd Sports' article
-- API, as yt-dlp's PremiershipRugbyIE reads it.

local VALID = { [[https?://(?:\w+\.)premiershiprugby\.(?:com)/watch/(?P<id>[\w-]+)]] }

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
local function parse_resolution(s)
  if type(s) ~= "string" then return {} end
  local m = mmrl.re_search([[(?<![a-zA-Z0-9])(?P<w>\d+)\s*[xX×,]\s*(?P<h>\d+)(?![a-zA-Z0-9])]], s)
  if m then return { width = tonumber(m.w), height = tonumber(m.h) } end
  m = mmrl.re_search([[(?<![a-zA-Z0-9])(\d+)[pPiI](?![a-zA-Z0-9])]], s)
  if m then return { height = tonumber(m[1]) } end
  m = mmrl.re_search([[\b([48])[kK]\b]], s)
  if m then return { height = tonumber(m[1]) * 540 } end
  return {}
end


-- traverse_obj's `...`: the values of a list or an object.
local function each(v)
  if type(v) ~= "table" or v == mmrl.null then return {} end
  if is_dict(v) then
    local out = {}
    for _, k in ipairs(mmrl.keys(v)) do out[#out + 1] = v[k] end
    return out
  end
  return v
end

return {
  name = "PremiershipRugby",
  hosts = { "*.premiershiprugby.com" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local display_id = m.id
    mmrl.report(display_id .. ": Downloading JSON metadata")
    local body = mmrl.fetch("https://article-cms-api.incrowdsports.com/v2/articles/slug/" .. display_id .. "?clientId=PRL",
      { require_ok = true, note = "Unable to download JSON metadata", video_id = display_id }).body
    local data = mmrl.parse_json(body, display_id)
    local article = key(key(data, "data", display_id), "article", display_id)
    local content = key(key(article, "heroMedia", display_id), "content", display_id)
    local media, subs = m3u8(key(content, "videoLink", display_id), display_id, { no_ext = true })
    local video_id = key(content, "sourceSystemId", display_id)

    local categories = {}
    local cats = get(article, "categories")
    local list = {}
    if is_list(cats) then list = cats elseif is_dict(cats) then for _, k in ipairs(mmrl.keys(cats)) do list[#list + 1] = cats[k] end end
    for _, c in ipairs(list) do
      local t = get(c, "text")
      if t ~= nil then categories[#categories + 1] = t end
    end
    local hero = get(article, "heroMedia")
    return {
      id = video_id,
      display_id = display_id,
      title = get(hero, "title"),
      media = media,
      subtitles = subs or mmrl.ordered(),
      thumbnail = get(content, "videoThumbnail"),
      duration = nonnull(mmrl.int_or_none(get(get(content, "metadata"), "msDuration"), 1000)),
      tags = get(article, "tags"),
      categories = categories,
    }
  end,
}
