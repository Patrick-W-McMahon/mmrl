-- Acast shows (www.acast.com/<show>, shows.acast.com/<show>, play.acast.com/s/<show>): every episode the show's feed
-- lists, as yt-dlp's ACastChannelIE reads them. A link with an episode after the show is an episode instead.

local VALID = {
  [[https?://(?:(?:(?:www|shows)\.)?acast\.com/|play\.acast\.com/s/)(?P<id>[^/#?]+)/?(?:[?#]|$)]],
}

local function is_dict(x) return type(x) == "table" and x ~= mmrl.null and (next(x) == nil or #x == 0) end

local function nonnull(v) if v == mmrl.null then return nil end return v end

-- Python's obj[k] on JSON: a KeyError becomes yt-dlp's extractor error for `id`.
local function key(obj, k, id)
  if not is_dict(obj) or obj[k] == nil then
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

-- yt-dlp's clean_podcast_url: drops the tracking prefixes podcast hosts put in front of the file's address.
local function clean_podcast_url(url)
  url = mmrl.re_sub(
    [[(?:(?:chtbl\.com/track|media\.blubrry\.com|play\.podtrac\.com|chrt\.fm/track|mgln\.ai/e)(?:/[^/.]+)?|]] ..
    [[(?:dts|www)\.podtrac\.com/(?:pts/)?redirect\.[0-9a-z]{3,4}|flex\.acast\.com|pd(?:cn\.co|st\.fm)/e|]] ..
    [[[0-9]\.gum\.fm|pscrb\.fm/rss/p)/]], "", url)
  url = mmrl.re_sub([[^\w+://(\w+://)]], [[\1]], url)
  return url
end

local function get(obj, k) return nonnull(obj[k]) end

-- _extract_episode: one episode, with the show's fields over it.
local function extract_episode(episode, show_info, id)
  local title = key(episode, "title", id)
  local episode_id = key(episode, "id", id)
  local media_url = key(episode, "url", id)
  local description = get(episode, "description")
  if not truthy(description) then description = get(episode, "summary") end
  local info = {
    id = episode_id,
    display_id = get(episode, "episodeUrl"),
    title = title,
    description = description ~= nil and nonnull(mmrl.clean_html(description)) or nil,
    thumbnail = get(episode, "image"),
    timestamp = type(get(episode, "publishDate")) == "string" and nonnull(mmrl.parse_iso8601(episode.publishDate)) or nil,
    duration = nonnull(mmrl.int_or_none(get(episode, "duration"))),
    season_number = nonnull(mmrl.int_or_none(get(episode, "season"))),
    episode = title,
    episode_number = nonnull(mmrl.int_or_none(get(episode, "episode"))),
    single_format = true,
    media = { { url = clean_podcast_url(media_url), kind = "video",
      filesize = nonnull(mmrl.int_or_none(get(episode, "contentLength"))) } },
  }
  for k, v in pairs(show_info) do info[k] = v end
  return info
end

-- _extract_show_info: the show's author and title.
local function show_info(show)
  return { creator = get(show, "author"), series = get(show, "title") }
end

return {
  name = "acast:channel",
  key = "ACastChannel",
  hosts = { "acast.com", "www.acast.com", "shows.acast.com", "play.acast.com" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local slug = m.id
    mmrl.report(slug .. ": Downloading JSON metadata")
    local body = mmrl.fetch("https://feeder.acast.com/api/v1/shows/" .. slug,
      { require_ok = true, note = "Unable to download JSON metadata", video_id = slug }).body
    local show = mmrl.parse_json(body, slug)
    local info = show_info(show)
    local entries = {}
    local episodes = get(show, "episodes")
    if truthy(episodes) then
      for _, episode in ipairs(episodes) do entries[#entries + 1] = extract_episode(episode, info, slug) end
    end
    return { type = "playlist", id = get(show, "id"), title = get(show, "title"), description = get(show, "description"),
      entries = entries }
  end,
}
