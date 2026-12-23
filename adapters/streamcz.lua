-- Stream.cz and Televize Seznam episodes (stream.cz/<show>/<slug>-<n>): the episode from Seznam's GraphQL API, then
-- its SPL playlist's TS and MP4 streams and subtitles, as yt-dlp's StreamCZIE reads them.

local VALID = { [[https?://(?:www\.)?(?:stream|televizeseznam)\.cz/[^?#]+/(?P<display_id>[^?#]+)-(?P<id>[0-9]+)]] }

-- The GraphQL query, word for word as yt-dlp sends it.
local QUERY = "\n                    query LoadEpisode($urlName : String){ episode(urlName: $urlName){ ...VideoDetailFragmentOnEpisode } }\n                    fragment VideoDetailFragmentOnEpisode on Episode {\n                        id\n                        spl\n                        urlName\n                        name\n                        perex\n                        duration\n                        views\n                    }"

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

-- traverse_obj's `...`: a list's items or a dict's values.
local function each(v)
  if is_list(v) then return v end
  local out = {}
  if is_dict(v) then for _, k in ipairs(mmrl.keys(v)) do out[#out + 1] = v[k] end end
  return out
end

-- Python's obj[k] where obj may be None: a TypeError before any KeyError.
local function sub(obj, k, id)
  if obj == nil or obj == mmrl.null then mmrl.fail("'NoneType' object is not subscriptable", nil, { bare = true }) end
  return key(obj, k, id)
end

local function json_of(url, id, note, opts)
  mmrl.report(id .. ": " .. note)
  local o = { require_ok = true, note = "Unable to download JSON metadata", video_id = id }
  for k, v in pairs(opts or {}) do o[k] = v end
  return mmrl.parse_json(mmrl.fetch(url, o).body, id)
end

local function formats_of(spl_url, video)
  local out = {}
  local groups = {
    { "ts", -1, get(get(video, "http_stream"), "qualities") },
    { "mp4", 1, get(video, "mp4") },
  }
  for _, g in ipairs(groups) do
    local ext, pref, streams = g[1], g[2], g[3]
    if not truthy(streams) then streams = {} end
    for _, format_id in ipairs(is_dict(streams) and mmrl.keys(streams) or {}) do
      local stream = streams[format_id]
      if truthy(get(stream, "url")) then
        local resolution = get(stream, "resolution")
        local width = is_list(resolution) and nonnull(resolution[1]) or nil
        local height = is_list(resolution) and nonnull(resolution[2]) or nil
        if not truthy(height) then height = nonnull(mmrl.int_or_none((format_id:gsub("p", "")))) end
        local f = {
          kind = "video",
          format_id = format_id .. "-" .. ext,
          ext = ext,
          source_preference = pref,
          url = mmrl.urljoin(spl_url, stream.url),
          bitrate_kbps = nonnull(mmrl.float_or_none(get(stream, "bandwidth"), 1000)),
          -- yt-dlp's None here replaces the episode's duration when this format is the one chosen.
          duration = mmrl.float_or_none(get(stream, "duration"), 1000) or mmrl.null,
          width = width,
          height = height,
        }
        local codec = get(stream, "codec")
        local c = mmrl.parse_codecs(codec)
        for _, k in ipairs(mmrl.keys(c)) do f[k] = nonnull(c[k]) end
        out[#out + 1] = f
      end
    end
  end
  return out
end

return {
  name = "StreamCZ",
  hosts = { "stream.cz", "www.stream.cz", "televizeseznam.cz", "www.televizeseznam.cz" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local display_id, video_id = m.display_id, m.id
    local body = '{"variables": {"urlName": ' .. mmrl.json_encode(video_id) .. '}, "query": ' .. mmrl.json_encode(QUERY) .. '}'
    local resp = json_of("https://www.televizeseznam.cz/api/graphql", video_id, "Downloading GraphQL result", {
      method = "POST", body = body, headers = { ["Content-Type"] = "application/json;charset=UTF-8" },
    })
    local data = sub(sub(resp, "data", video_id), "episode", video_id)

    local spl = sub(data, "spl", video_id)
    if type(spl) ~= "string" then
      mmrl.fail("unsupported operand type(s) for +: '" .. type_name(spl) .. "' and 'str'", nil, { bare = true })
    end
    local spl_url = spl .. "spl2,3"
    local metadata = json_of(spl_url, video_id, "Downloading playlist")
    if is_dict(metadata) and metadata.Location ~= nil and metadata.data == nil then
      spl_url = metadata.Location
      metadata = json_of(spl_url, video_id, "Downloading redirected playlist")
    end
    local video = key(metadata, "data", video_id)

    local subtitles = mmrl.ordered()
    local subs_all = is_dict(video) and video.subtitles
    if subs_all == nil then subs_all = {} end
    for _, s in ipairs(each(subs_all)) do
      local lang = get(s, "language")
      if truthy(lang) then
        local urls = get(s, "urls")
        for _, ext in ipairs(is_dict(urls) and mmrl.keys(urls) or {}) do
          local list = subtitles[lang] or {}
          list[#list + 1] = { ext = ext, url = mmrl.urljoin(spl_url, urls[ext]) }
          subtitles[lang] = list
        end
      end
    end

    return {
      id = video_id,
      display_id = display_id,
      title = get(data, "name"),
      description = get(data, "perex"),
      duration = nonnull(mmrl.float_or_none(get(data, "duration"))),
      view_count = nonnull(mmrl.int_or_none(get(data, "views"))),
      media = formats_of(spl_url, video),
      subtitles = subtitles,
    }
  end,
}
