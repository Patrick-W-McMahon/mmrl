-- Libsyn (html5-player.libsyn.com/embed/episode/id/<id>): podcast episodes from Libsyn's player page, which keeps
-- the episode in a playlistItem script variable, as yt-dlp's LibsynIE reads them.

local VALID = [[(?P<mainurl>https?://html5-player\.libsyn\.com/embed/episode/id/(?P<id>[0-9]+))]]

local function truthy(x)
  return x ~= nil and x ~= mmrl.null and x ~= false and x ~= "" and x ~= 0
    and not (type(x) == "table" and next(x) == nil)
end

local function get(t, k)
  local v = t[k]
  if v == mmrl.null then return nil end
  return v
end

-- A fatal _search_regex: yt-dlp's "Unable to extract <name>", with the episode's id.
local function search(pattern, text, name, video_id)
  local v = mmrl.search_regex(pattern, text, name, { default = mmrl.null })
  if v == nil or v == mmrl.null then mmrl.fail("Unable to extract " .. name, video_id, { expected = false }) end
  return v
end

return {
  name = "Libsyn",
  hosts = { "html5-player.libsyn.com" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local page_url, video_id = m.mainurl, m.id
    mmrl.report(video_id .. ": Downloading webpage")
    local webpage = mmrl.fetch(page_url, { require_ok = true, note = "Unable to download webpage", video_id = video_id }).body

    local data = mmrl.parse_json(search([[var\s+playlistItem\s*=\s*({.+?});]], webpage, "JSON data block", video_id),
      video_id)

    local episode_title = get(data, "item_title")
    if not truthy(episode_title) then episode_title = mmrl.get_element_by_class("episode-title", webpage) end
    if not truthy(episode_title) then
      episode_title = search({ [[data-title="([^"]+)"]], [[<title>(.+?)</title>]] }, webpage, "episode title", video_id)
    end
    episode_title = mmrl.strip_or_none(episode_title)

    local podcast_title = mmrl.search_regex([[<h3>([^<]+)</h3>]], webpage, "podcast title", { default = mmrl.null })
    if not truthy(podcast_title) then podcast_title = mmrl.get_element_by_class("podcast-title", webpage) end
    if podcast_title == mmrl.null then podcast_title = nil end
    podcast_title = mmrl.strip_or_none(mmrl.clean_html(podcast_title))
    if podcast_title == mmrl.null then podcast_title = nil end

    local title = truthy(podcast_title) and (podcast_title .. " - " .. episode_title) or episode_title

    local media = {}
    for _, pair in ipairs({ { "media_url_libsyn", "libsyn" }, { "media_url", "main" }, { "download_link", "download" } }) do
      local f_url = get(data, pair[1])
      if truthy(f_url) then media[#media + 1] = { url = f_url, format_id = pair[2], kind = "video" } end
    end

    local description = mmrl.html_search_regex([[<p\s+id="info_text_body">(.+?)</p>]], webpage, "description",
      { default = mmrl.null })
    if description == mmrl.null then description = nil end
    if truthy(description) then description = mmrl.strip_or_none((description:gsub("\u{A0}", " "))) end

    local release = mmrl.search_regex([[<div class="release_date">Released: ([^<]+)<]], webpage, "release date",
      { default = mmrl.null })
    if not truthy(release) then release = get(data, "release_date") end

    return {
      id = video_id,
      title = title,
      description = description,
      thumbnail = get(data, "thumbnail_url"),
      upload_date = mmrl.unified_strdate(release),
      duration = mmrl.parse_duration(get(data, "duration")),
      media = media,
    }
  end,
}
