-- iHeartRadio podcasts (iheart.com/podcast/<slug>-<id>, iheartpodcastnetwork.com): every episode, as yt-dlp's
-- IHeartRadioPodcastIE lists them, each read from its own iheartradio: link.

local VALID = { [[https?://(?:www\.)?iheart(?:podcastnetwork)?\.com/podcast/[^/?&#]+-(?P<id>\d+)/?(?:[?#&]|$)]] }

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


-- _extract_episode: what an episode in iHeartRadio's API gives every result.
local function extract_episode(episode)
  local description = get(episode, "description")
  return {
    thumbnail = get(episode, "imageUrl"),
    description = description ~= nil and nonnull(mmrl.clean_html(description)) or nil,
    timestamp = nonnull(mmrl.int_or_none(get(episode, "startDate"), 1000)),
    duration = nonnull(mmrl.int_or_none(get(episode, "duration"))),
  }
end

-- _call_api: iHeartRadio's podcast API at a path.
local function call_api(path, id, fatal)
  mmrl.report(id .. ": Downloading JSON metadata")
  local r = mmrl.fetch("https://api.iheart.com/api/v3/podcast/" .. path, {
    require_ok = fatal ~= false, fatal = fatal, note = "Unable to download JSON metadata", video_id = id })
  if not r then return nil end
  return mmrl.parse_json(r.body, id, fatal == false and { fatal = false } or nil)
end

return {
  name = "iheartradio:podcast",
  key = "IHeartRadioPodcast",
  hosts = { "iheart.com", "www.iheart.com", "iheartpodcastnetwork.com", "www.iheartpodcastnetwork.com" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local podcast_id = m.id
    local path = "podcasts/" .. podcast_id
    local episodes = key(call_api(path .. "/episodes?limit=1000000000", podcast_id), "data", podcast_id)

    local entries = {}
    for _, episode in ipairs(episodes) do
      local episode_id = nonnull(mmrl.str_or_none(get(episode, "id")))
      if truthy(episode_id) then
        local info = extract_episode(episode)
        info.type = "url"
        info.id = episode_id
        info.title = get(episode, "title")
        info.url = "iheartradio:" .. episode_id
        info.ie = "IHeartRadio"
        entries[#entries + 1] = info
      end
    end

    local podcast = call_api(path, podcast_id, false)
    if not truthy(podcast) then podcast = {} end
    return { type = "playlist", id = podcast_id, title = get(podcast, "title"), description = get(podcast, "description"),
      entries = entries }
  end,
}
