-- Spreaker shows (api.spreaker.com/show/<id>, spreaker.com/podcast/<slug>--<id>): every episode, a hundred to a page
-- from Spreaker's API, as yt-dlp's SpreakerShowIE reads them.

local VALID = {
  [[https?://api\.spreaker\.com/show/(?P<id>\d+)]],
  [[https?://(?:www\.)?spreaker\.com/podcast/[\w-]+--(?P<id>[\d]+)]],
  [[https?://(?:www\.)?spreaker\.com/show/(?P<id>\d+)/episodes/feed]],
}

local function is_dict(x) return type(x) == "table" and x ~= mmrl.null and (next(x) == nil or #x == 0) end

local function nonnull(v) if v == mmrl.null then return nil end return v end

-- Python's obj[k] on JSON: a KeyError becomes yt-dlp's extractor error for `id`, or with no id the bare KeyError.
local function key(obj, k, id)
  if not is_dict(obj) or obj[k] == nil then
    -- Outside the extractor, as a show's pages are read, Python's KeyError shows as it is.
    if id == nil then mmrl.fail("'" .. k .. "'", nil, { bare = true }) end
    mmrl.fail(id .. ": An extractor error has occurred. (caused by KeyError('" .. k .. "'))", nil,
      { expected = false, bare = true })
  end
  return obj[k]
end

-- try_get(obj, getter): the value at the path, or nothing where a step is missing.
local function dig(obj, ...)
  for _, k in ipairs({ ... }) do
    if not is_dict(obj) or obj[k] == nil then return nil, false end
    obj = obj[k]
  end
  return obj, true
end

local function py_str(v)
  if math.type(v) == "integer" then return tostring(v) end
  if type(v) == "number" then return mmrl.str_or_none(v) end
  return tostring(v)
end

-- _extract_episode: one episode from Spreaker's API, as yt-dlp's spreaker.py reads it.
local function extract_episode(data, id_for_errors, episode_id)
  local title = key(data, "title", id_for_errors)
  local download_url = key(data, "download_url", id_for_errors)

  local series = dig(data, "show", "title")
  if type(series) ~= "string" then series = nil end
  local uploader = dig(data, "author", "fullname")
  if type(uploader) ~= "string" then uploader = nil end

  local thumbnails = {}
  for _, image in ipairs({ "image_original", "image_medium", "image" }) do
    local image_url = mmrl.url_or_none(nonnull(data[image .. "_url"]))
    if image_url and image_url ~= mmrl.null then thumbnails[#thumbnails + 1] = { url = image_url } end
  end

  -- try_get with two getters: the first that does not raise, even when it gives null.
  local function stats(k)
    local v, ok = dig(data, k .. "s_count")
    if not ok then v = dig(data, "stats", k .. "s") end
    return mmrl.int_or_none(nonnull(v))
  end

  local function duration(k)
    local v = mmrl.float_or_none(nonnull(data[k]), 1000)
    if v == mmrl.null then return nil end
    return v
  end
  local length = duration("duration")
  if not length or length == 0 then length = duration("length") end

  local id = episode_id
  if not id or id == "" then id = py_str(key(data, "episode_id", id_for_errors)) end

  local timestamp = mmrl.unified_timestamp(nonnull(data.published_at))
  return {
    id = id,
    display_id = nonnull(mmrl.str_or_none(nonnull(data.permalink))),
    title = nonnull(title),
    description = nonnull(data.description),
    timestamp = nonnull(timestamp),
    uploader = uploader,
    uploader_id = nonnull(mmrl.str_or_none(nonnull(data.author_id))),
    creators = uploader and { uploader } or nil,
    duration = length,
    view_count = nonnull(stats("play")),
    like_count = nonnull(stats("like")),
    comment_count = nonnull(stats("message")),
    series = series,
    thumbnails = thumbnails,
    single_format = true,
    media = { { url = nonnull(download_url), format = "MPEG Layer 3", format_id = "mp3", container = "mp3", ext = "mp3",
      kind = "video" } },
  }
end

-- traverse_obj(parse_qs(url), ('key', 0)): the first key= in the link.
local function url_key(url)
  local q = mmrl.parse_qs(url)
  local v = q and q.key
  if type(v) == "table" then return v[1] end
  return nil
end

-- yt-dlp reads the pages from a generator, so each page is fetched only when the list is read that far.
local function page(token)
  local page_num, show_id, k = token:match("^(%d+)/(%d+)/?(.*)$")
  page_num = tonumber(page_num)
  if k == "" then k = nil end
  local query = { { "page", page_num }, { "max_per_page", 100 } }
  if k then query[#query + 1] = { "key", k } end
  mmrl.report(show_id .. ": Downloading JSON page " .. page_num)
  local body = mmrl.fetch("https://api.spreaker.com/show/" .. show_id .. "/episodes?" .. mmrl.urllib.urlencode(query),
    { require_ok = true, note = "Unable to download JSON metadata", video_id = show_id }).body
  local episodes = mmrl.parse_json(body, show_id)
  local result = { type = "playlist", entries = {} }
  local pager = dig(episodes, "response", "pager")
  if not is_dict(pager) or next(pager) == nil then return result end
  local results = pager.results
  if type(results) ~= "table" or results == mmrl.null or next(results) == nil or #results == 0 then return result end
  for _, r in ipairs(results) do
    if is_dict(r) then
      local e = extract_episode(r, nil)
      e.extractor_key = "Spreaker"
      result.entries[#result.entries + 1] = e
    end
  end
  if page_num ~= nonnull(pager.last_page) then
    result.next_page = (page_num + 1) .. "/" .. show_id .. "/" .. (k or "")
  end
  return result
end

return {
  name = "SpreakerShow",
  hosts = { "api.spreaker.com", "spreaker.com", "www.spreaker.com" },
  urls = VALID,

  extract = function(url)
    local m
    for _, p in ipairs(VALID) do m = m or mmrl.re_match(p, url) end
    if not m then return nil end
    return { type = "playlist", id = m.id, next_page = "1/" .. m.id .. "/" .. (url_key(url) or "") }
  end,
  page = page,
}
