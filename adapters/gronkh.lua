-- Gronkh.tv streams (gronkh.tv/watch/stream/<n>): the stream's HLS playlist, subtitles and chapters from Gronkh's
-- API, as yt-dlp's GronkhIE reads them.

local VALID = { [[https?://(?:www\.)?gronkh\.tv/(?:watch/)?streams?/(?P<id>\d+)]] }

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
  name = "Gronkh",
  hosts = { "gronkh.tv", "www.gronkh.tv" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    local data_json = download_json("https://api.gronkh.tv/v1/video/info?episode=" .. video_id, video_id)
    local pl = download_json("https://api.gronkh.tv/v1/video/playlist?episode=" .. video_id, video_id)
    local m3u8_url = key(pl, "playlist_url", video_id)
    local media, subtitles = m3u8(m3u8_url, video_id, { no_ext = true })
    subtitles = subtitles or mmrl.ordered()
    local vtt = get(data_json, "vtt_url")
    if truthy(vtt) then
      local list = subtitles.en or {}
      list[#list + 1] = { url = vtt, ext = "vtt" }
      subtitles.en = list
    end

    local chapters = {}
    for _, v in ipairs(each(get(data_json, "chapters"))) do
      local offset = is_dict(v) and v.offset
      local start = offset ~= nil and offset ~= false and nonnull(mmrl.float_or_none(nonnull(offset))) or nil
      if start ~= nil then
        local c = { start_time = start }
        if v.title ~= nil then c.title = nonnull(v.title) end
        chapters[#chapters + 1] = c
      end
    end

    return {
      id = video_id,
      title = get(data_json, "title"),
      view_count = get(data_json, "views"),
      thumbnail = get(data_json, "preview_url"),
      upload_date = nonnull(mmrl.unified_strdate(get(data_json, "created_at"))),
      media = media,
      subtitles = subtitles,
      duration = nonnull(mmrl.float_or_none(get(data_json, "source_length"))),
      chapters = #chapters > 0 and chapters or nil,
    }
  end,
}
