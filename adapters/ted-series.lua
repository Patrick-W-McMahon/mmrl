-- TED series (www.ted.com/series/..., with #season_N for one season), as yt-dlp's TedSeriesIE reads them.

local PATTERN = [[https?://www\.ted\.com/(?:series)(?:/lang/[^/#?]+)?/(?P<id>[\w-]+)(?:#season_(?P<season>\d+))?]]

local function talks(playlist, entries)
  local videos = type(playlist) == "table" and playlist.videos
  local nodes = type(videos) == "table" and videos.nodes
  if type(nodes) ~= "table" then error("TedSeries: a season lists no videos") end
  for _, entry in ipairs(nodes) do
    if type(entry) == "table" and entry.__typename == "Video" and type(entry.canonicalUrl) == "string" and entry.canonicalUrl ~= "" then
      entries[#entries + 1] = { type = "url", url = entry.canonicalUrl }
    end
  end
end

local function text(v)
  if type(v) == "string" and v ~= "" then return v end
  return nil
end

return {
  name = "TedSeries",
  hosts = { "www.ted.com" },
  urls = { PATTERN },

  extract = function(url)
    local m = mmrl.re_match(PATTERN, url)
    if not m then return nil end
    local display_id, season = m.id, m.season

    mmrl.report(display_id .. ": Downloading series webpage")
    local page = mmrl.fetch(url, { require_ok = true, note = "Unable to download webpage", video_id = display_id })
    local webpage = page.body
    local info = mmrl.search_nextjs_data(webpage, display_id).props.pageProps

    local entries = {}
    for _, s in ipairs(info.seasons) do
      -- yt-dlp compares the season in the URL, a string, with seasonNumber as the page gives it.
      if season == nil or s.seasonNumber == season then talks(s, entries) end
    end

    local series = type(info.series) == "table" and info.series or {}
    local series_id = series.id
    if series_id == mmrl.null then series_id = nil end
    if series_id ~= nil then series_id = tostring(series_id) end
    local series_name = text(series.name) or mmrl.og_search_title(webpage, { fatal = false })

    local id, title = series_id, series_name
    if season and series_id then id = series_id .. "_" .. season end
    if season then title = (series_name or "None") .. " Season " .. season end
    return {
      type = "playlist",
      id = id,
      title = title,
      description = mmrl.og_search_description(webpage),
      series = series_name,
      season_number = mmrl.int_or_none(season),
      entries = entries,
    }
  end,
}
