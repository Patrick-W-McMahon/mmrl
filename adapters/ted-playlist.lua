-- TED playlists (www.ted.com/playlists/...), as yt-dlp's TedPlaylistIE reads them.

local function talks(playlist)
  local entries = {}
  local videos = type(playlist) == "table" and playlist.videos
  local nodes = type(videos) == "table" and videos.nodes
  if type(nodes) ~= "table" then error("TedPlaylist: the playlist lists no videos") end
  for _, entry in ipairs(nodes) do
    if type(entry) == "table" and entry.__typename == "Video" and type(entry.canonicalUrl) == "string" and entry.canonicalUrl ~= "" then
      entries[#entries + 1] = { type = "url", url = entry.canonicalUrl }
    end
  end
  return entries
end

return {
  name = "TedPlaylist",
  hosts = { "www.ted.com" },
  urls = { [[https?://www\.ted\.com/(?:playlists(?:/\d+)?)(?:/lang/[^/#?]+)?/(?P<id>[\w-]+)]] },

  extract = function(url)
    local m = mmrl.re_match([[https?://www\.ted\.com/(?:playlists(?:/\d+)?)(?:/lang/[^/#?]+)?/(?P<id>[\w-]+)]], url)
    if not m then return nil end
    local display_id = m.id

    mmrl.report(display_id .. ": Downloading webpage")
    local page = mmrl.fetch(url, { require_ok = true, note = "Unable to download webpage", video_id = display_id })
    local webpage = page.body
    local playlist = mmrl.search_nextjs_data(webpage, display_id).props.pageProps.playlist

    local title = type(playlist.title) == "string" and playlist.title ~= "" and playlist.title or nil
    if not title then
      title = mmrl.og_search_title(webpage, { default = "" }):gsub(" | TED Talks", "")
      if title == "" then title = nil end
    end
    local id = playlist.id
    if id == mmrl.null then id = nil end
    return {
      type = "playlist",
      id = id and tostring(id),
      title = title,
      description = mmrl.og_search_description(webpage),
      entries = talks(playlist),
    }
  end,
}
