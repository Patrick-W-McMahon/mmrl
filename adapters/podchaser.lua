-- Podchaser episodes and podcasts (podchaser.com/podcasts/<slug>-<n>[/episodes/<slug>-<n>]): an episode's audio
-- and details, or a podcast's episodes 100 to a page, from Podchaser's API, as yt-dlp's PodchaserIE reads them.

local VALID = { [[https?://(?:www\.)?podchaser\.com/podcasts/[\w-]+-(?P<podcast_id>\d+)(?:/episodes/[\w-]+-(?P<id>\d+))?]] }

local PAGE_SIZE = 100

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

-- A JSON object with its keys in this order.
local function obj(pairs_list)
  local t = mmrl.ordered()
  for _, p in ipairs(pairs_list) do t[p[1]] = p[2] end
  return t
end

local function str_only(v) if type(v) == "string" then return v end end
local function int_str(v) if math.type(v) == "integer" then return tostring(v) end end

-- Python's [:30].rstrip('-') on a slug.
local function trim_slug(s)
  local cut = mmrl.re_match([[^.{0,30}]], s)[0]
  return (cut:gsub("%-+$", ""))
end

-- _parse_episode: the episode's own fields, then the podcast's.
local function parse_episode(episode, podcast, id)
  local ep = is_dict(episode) and episode or {}
  local episode_id = int_str(nonnull(ep.id))
  if episode_id == nil then mmrl.fail("Unable to extract episode ID", id, { expected = false }) end
  local audio = mmrl.url_or_none(nonnull(ep.audio_url))
  local air = nonnull(ep.air_date)
  local info = {
    id = episode_id,
    title = str_only(ep.title),
    description = str_only(ep.description),
    thumbnail = mmrl.url_or_none(nonnull(ep.image_url)),
    duration = nonnull(mmrl.int_or_none(nonnull(ep.length))),
    timestamp = type(air) == "string" and nonnull(mmrl.unified_timestamp(air)) or nil,
    average_rating = nonnull(mmrl.float_or_none(nonnull(ep.rating))),
    single_format = audio ~= nil,
    media = audio and { { kind = "audio", url = audio, vcodec = "none" } } or {},
  }
  local pod = is_dict(podcast) and podcast or {}
  info.series = str_only(pod.title)
  info.series_id = int_str(nonnull(pod.id))
  local categories, seen = {}, {}
  for _, holder in ipairs({ get(pod, "summary"), pod }) do
    local cats = get(holder, "categories")
    for _, c in ipairs(is_list(cats) and cats or {}) do
      local text = str_only(get(c, "text"))
      if truthy(text) and not seen[text] then seen[text] = true; categories[#categories + 1] = text end
    end
  end
  info.categories = categories
  local tags = {}
  local tag_list = get(pod, "tags")
  for _, t in ipairs(is_list(tag_list) and tag_list or {}) do
    local text = str_only(get(t, "text"))
    if text then tags[#tags + 1] = text end
  end
  if is_list(tag_list) then info.tags = tags end

  if truthy(info.series_id) then
    local podcast_slug = str_only(pod.slug)
    if not truthy(podcast_slug) then podcast_slug = "podcast" end
    local episode_slug = str_only(ep.slug)
    if not truthy(episode_slug) then episode_slug = "episode" end
    info.webpage_url = "https://www.podchaser.com/podcasts/" .. trim_slug(podcast_slug) .. "-" .. info.series_id
      .. "/" .. trim_slug(episode_slug) .. "-" .. episode_id
  end
  return info
end

local function call_api(path, id, opts)
  return download_json("https://api.podchaser.com/" .. path, id, opts)
end

-- OnDemandPagedList: a page with fewer than PAGE_SIZE episodes is the last.
-- The podcast read up front rides along in the page token, as yt-dlp's partial carries it.
local function list_page(podcast_id, podcast, page)
  local resp = call_api("list/episode", podcast_id, {
    method = "POST",
    headers = { ["Content-Type"] = "application/json;charset=utf-8" },
    body = mmrl.json_encode(obj({
      { "start", page * PAGE_SIZE }, { "count", PAGE_SIZE }, { "sort_order", "SORT_ORDER_RECENT" },
      { "filters", obj({ { "podcast_id", podcast_id } }) }, { "options", mmrl.ordered() },
    })),
  })
  local entries = {}
  for _, episode in ipairs(each(key(resp, "entities", nil))) do entries[#entries + 1] = parse_episode(episode, podcast) end
  local result = { type = "playlist", entries = entries }
  if #entries >= PAGE_SIZE then result.next_page = mmrl.json_encode({ podcast_id, page + 1, podcast }) end
  return result
end

return {
  name = "Podchaser",
  hosts = { "podchaser.com", "www.podchaser.com" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local podcast_id, episode_id = m.podcast_id, m.id
    local podcast = call_api("podcasts/" .. podcast_id, episode_id or podcast_id)
    if not episode_id then
      if not is_dict(podcast) then
        mmrl.fail("'" .. type_name(podcast) .. "' object has no attribute 'get'", nil, { bare = true })
      end
      return { type = "playlist", id = nonnull(mmrl.str_or_none(nonnull(podcast.id))), title = get(podcast, "title"),
        description = get(podcast, "description"), next_page = mmrl.json_encode({ podcast_id, 0, podcast }) }
    end
    local episode = call_api("podcasts/" .. podcast_id .. "/episodes/" .. episode_id .. "/player_ids", episode_id)
    return parse_episode(episode, podcast, episode_id)
  end,

  page = function(token)
    local t = mmrl.json_decode(token)
    return list_page(t[1], t[3], t[2])
  end,
}
