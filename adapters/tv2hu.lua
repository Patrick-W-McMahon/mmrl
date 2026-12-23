-- TV2 Play (tv2play.hu/<slug>): a video's HLS stream from TV2 Play's search and streaming APIs, or a show page's
-- ribbons as a playlist, as yt-dlp's TV2HuIE reads them.

local VALID = { [[https?://(?:www\.)?tv2play\.hu/(?!szalag/)(?P<id>[^#&?]+)]] }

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

-- Python's obj[k] on JSON for a dict or None.
local function sub(obj, k, id)
  if obj == nil or obj == mmrl.null then mmrl.fail("'NoneType' object is not subscriptable", nil, { bare = true }) end
  return key(obj, k, id)
end

-- traverse_obj's `...`: a list's items or a dict's values.
local function each(v)
  if is_list(v) then return v end
  local out = {}
  if is_dict(v) then for _, k in ipairs(mmrl.keys(v)) do out[#out + 1] = v[k] end end
  return out
end

return {
  name = "tv2play.hu",
  key = "TV2Hu",
  hosts = { "tv2play.hu", "www.tv2play.hu" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local slug = m.id
    local json_data = download_json("https://tv2play.hu/api/search/" .. slug, slug)
    local content_type = sub(json_data, "contentType", slug)

    if content_type == "showpage" then
      local ribbon_ids
      for _, page in ipairs(each(get(json_data, "pages"))) do
        for _, tab in ipairs(each(get(page, "tabs"))) do
          local ids = get(tab, "ribbonIds")
          if is_list(ids) then ribbon_ids = ids break end
        end
        if ribbon_ids then break end
      end
      if not ribbon_ids then mmrl.fail("'NoneType' object is not iterable", nil, { bare = true }) end
      local entries = {}
      for _, ribbon_id in ipairs(ribbon_ids) do
        local rid = py_str(ribbon_id)
        entries[#entries + 1] = { type = "url", url = "https://tv2play.hu/szalag/" .. rid, ie = "TV2HuSeries", id = rid }
      end
      return { type = "playlist", id = slug, entries = entries }
    elseif content_type ~= "video" then
      return mmrl.unsupported(url)
    end

    local video_id = py_str(sub(json_data, "id", slug))
    local player_id = get(json_data, "playerId")
    local series_json = json_data.seriesInfo
    if series_json == nil then series_json = {} end

    local streaming = download_json("https://tv2play.hu/api/streaming-url?playerId=" .. (player_id == nil and "None" or py_str(player_id)), video_id)
    local video_json = download_json(sub(streaming, "url", slug), video_id)
    local m3u8_url = mmrl.proto_relative_url(get(get(video_json, "bitrates"), "hls"))
    local media, subtitles = m3u8(m3u8_url, video_id, { no_ext = true })

    local title = sub(json_data, "title", slug)
    local thumb = get(json_data, "thumbnailUrl")
    if type(thumb) ~= "string" then mmrl.fail('can only concatenate str (not "NoneType") to str', nil, { bare = true }) end
    local uploaded = get(json_data, "uploadedAt")
    if type(uploaded) ~= "string" then mmrl.fail("'NoneType' object has no attribute 'replace'", nil, { bare = true }) end
    if series_json == mmrl.null then mmrl.fail("'NoneType' object has no attribute 'get'", nil, { bare = true }) end
    return {
      id = video_id,
      title = title,
      series = get(json_data, "seriesTitle"),
      duration = get(json_data, "length"),
      description = get(json_data, "description"),
      thumbnail = "https://tv2play.hu" .. thumb,
      release_date = (uploaded:gsub("%.", "")),
      season_number = get(series_json, "seasonNr"),
      episode_number = get(series_json, "episodeNr"),
      media = media,
      subtitles = subtitles or mmrl.ordered(),
    }
  end,
}
