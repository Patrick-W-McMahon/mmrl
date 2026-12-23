-- Player FM episodes (player.fm/series/<show>/<episode>): the episode's JSON, which Player FM serves at the page's
-- address with .json added, as yt-dlp's PlayerFmIE reads it.

local VALID = { [[(?P<url>https?://(?:www\.)?player\.fm/(?:series/)?[\w-]+/(?P<id>[\w-]+))]] }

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

-- clean_podcast_url: the episode's address with podcast trackers' redirects taken off.
local function clean_podcast_url(url)
  url = mmrl.re_sub(
    [[(?:(?:chtbl\.com/track|media\.blubrry\.com|play\.podtrac\.com|chrt\.fm/track|mgln\.ai/e)(?:/[^/.]+)?|]] ..
    [[(?:dts|www)\.podtrac\.com/(?:pts/)?redirect\.[0-9a-z]{3,4}|flex\.acast\.com|pd(?:cn\.co|st\.fm)/e|]] ..
    [[[0-9]\.gum\.fm|pscrb\.fm/rss/p)/]], "", url)
  url = mmrl.re_sub([[^\w+://(\w+://)]], [[\1]], url)
  return url
end


local function int_only(v) if math.type(v) == "integer" then return v end return nil end

return {
  name = "PlayerFm",
  hosts = { "player.fm", "www.player.fm" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local display_id = m.id
    local data = download_json(m.url .. ".json", display_id)

    local info = { display_id = display_id, single_format = true }
    local id = int_only(get(data, "id"))
    info.id = id and tostring(id) or nil
    local media = { kind = "audio", vcodec = "none" }
    local u = str(get(data, "url"))
    if u then media.url = clean_podcast_url(u) end
    media.filesize = nonnull(mmrl.int_or_none(get(data, "size")))
    info.media = { media }
    info.title = str(get(data, "title"))
    local description = str(get(data, "description"))
    if description then info.description = nonnull(mmrl.clean_html(description)) end
    info.duration = nonnull(mmrl.int_or_none(get(data, "duration")))
    info.timestamp = nonnull(mmrl.int_or_none(get(data, "publishedAt")))
    -- The episode's picture, or else the show's.
    local series = get(data, "series")
    for _, img in ipairs({ get(data, "image"), get(series, "image") }) do
      local t = str(get(img, "url"))
      t = t and nonnull(mmrl.url_or_none(t))
      if t then info.thumbnail = t break end
    end
    local author = str(get(series, "author"))
    if author and author ~= "" then info.creators = { author } end
    return info
  end,
}
