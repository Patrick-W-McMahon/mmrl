-- Simplecast shows (<show>.simplecast.com): every episode of the show Simplecast's search finds for the page's
-- address, as yt-dlp's SimplecastPodcastIE reads them, once the list is read.

local UUID = [[[\da-f]{8}-(?:[\da-f]{4}-){3}[\da-f]{12}]]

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

-- Python's `a or b` on JSON values.
local function truthy(v)
  return v ~= nil and v ~= mmrl.null and v ~= false and v ~= 0 and v ~= ""
    and not (type(v) == "table" and next(v) == nil)
end

local function get(obj, k) if not is_dict(obj) then return nil end return nonnull(obj[k]) end

local function either(a, b) if truthy(a) then return a end return b end

-- yt-dlp's clean_podcast_url: drops the tracking prefixes podcast hosts put in front of the file's address.
local function clean_podcast_url(url)
  url = mmrl.re_sub(
    [[(?:(?:chtbl\.com/track|media\.blubrry\.com|play\.podtrac\.com|chrt\.fm/track|mgln\.ai/e)(?:/[^/.]+)?|]] ..
    [[(?:dts|www)\.podtrac\.com/(?:pts/)?redirect\.[0-9a-z]{3,4}|flex\.acast\.com|pd(?:cn\.co|st\.fm)/e|]] ..
    [[[0-9]\.gum\.fm|pscrb\.fm/rss/p)/]], "", url)
  url = mmrl.re_sub([[^\w+://(\w+://)]], [[\1]], url)
  return url
end

-- _call_api: Simplecast's API at a path.
local function call_api(path, id)
  mmrl.report(id .. ": Downloading JSON metadata")
  local body = mmrl.fetch("https://api.simplecast.com/" .. path,
    { require_ok = true, note = "Unable to download JSON metadata", video_id = id }).body
  return mmrl.parse_json(body, id)
end

-- _call_search_api: Simplecast's search for the page's own address, posted as a form.
local function call_search_api(resource, id, page_url)
  mmrl.report(id .. ": Downloading JSON metadata")
  local body = mmrl.fetch("https://api.simplecast.com/" .. resource .. "s/search", {
    method = "POST", body = mmrl.urllib.urlencode({ { "url", page_url } }),
    headers = { ["Content-Type"] = "application/x-www-form-urlencoded" },
    require_ok = true, note = "Unable to download JSON metadata", video_id = id }).body
  return mmrl.parse_json(body, id)
end

-- _parse_episode: one episode as Simplecast's API gives it.
local function parse_episode(episode, id)
  local episode_id = key(episode, "id", id)
  local title = mmrl.strip_or_none(key(episode, "title", id))
  local audio_file = either(get(episode, "audio_file"), {})
  local audio_file_url = either(get(audio_file, "url"), get(episode, "audio_file_url"))
  if not truthy(audio_file_url) then audio_file_url = key(episode, "enclosure_url", id) end

  local season = either(get(episode, "season"), {})
  local season_href = get(season, "href")
  local season_id
  if truthy(season_href) then
    season_id = nonnull(mmrl.search_regex("https?://api.simplecast.com/seasons/(" .. UUID .. ")", season_href,
      "season id", { default = mmrl.null }))
  end

  local webpage_url = get(episode, "episode_url")
  local channel_url
  if truthy(webpage_url) then
    channel_url = nonnull(mmrl.search_regex([[(https?://[^/]+\.simplecast\.com)]], webpage_url, "channel url",
      { default = mmrl.null }))
  end

  local podcast = get(episode, "podcast")
  local timestamp = get(episode, "published_at")
  return {
    id = episode_id,
    display_id = get(episode, "slug"),
    title = title,
    webpage_url = webpage_url or mmrl.null,
    channel_url = channel_url,
    series = get(podcast, "title"),
    season_number = nonnull(mmrl.int_or_none(get(season, "number"))),
    season_id = season_id,
    episode_id = episode_id,
    episode_number = nonnull(mmrl.int_or_none(get(episode, "number"))),
    timestamp = type(timestamp) == "string" and nonnull(mmrl.parse_iso8601(timestamp)) or nil,
    duration = nonnull(mmrl.int_or_none(get(episode, "duration"))),
    single_format = true,
    media = { { url = clean_podcast_url(audio_file_url), kind = "video",
      filesize = nonnull(mmrl.int_or_none(either(get(audio_file, "size"), get(episode, "audio_file_size")))) } },
  }
end

local VALID = { [[https?://(?!(?:api|cdn|embed|feeds|player)\.)(?P<id>[^/]+)\.simplecast\.com(?!/episodes/[^/?&#]+)]] }

return {
  name = "simplecast:podcast",
  key = "SimplecastPodcast",
  hosts = { "*.simplecast.com" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local site = call_search_api("site", m.id, url)
    local podcast = key(site, "podcast", m.id)
    local podcast_id = key(podcast, "id", m.id)
    return { type = "playlist", id = podcast_id, title = get(podcast, "title"),
      next_page = mmrl.json_encode({ id = podcast_id, title = get(podcast, "title") or mmrl.null }) }
  end,

  -- The episodes are read only as the list is read, as yt-dlp's generator reads them.
  page = function(token)
    local t = mmrl.parse_json(token)
    local episodes = call_api("podcasts/" .. t.id .. "/episodes", t.id)
    local entries = {}
    local collection = get(episodes, "collection")
    if truthy(collection) then
      for _, episode in ipairs(collection) do
        local info = parse_episode(episode, nil)
        info.series = nonnull(t.title)
        entries[#entries + 1] = info
      end
    end
    return { type = "playlist", entries = entries }
  end,
}
