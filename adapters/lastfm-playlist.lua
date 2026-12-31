-- Last.fm artist and tag pages (last.fm/music/<artist>, last.fm/tag/<tag>): the YouTube links the pages play, as
-- yt-dlp's LastFMPlaylistIE reads them.

local VALID = { [[https?://(?:www\.)?last\.fm/(music|tag)/(?P<id>[^/]+)(?:/[^/]+)?/?(?:[?#]|$)]] }

local function truthy(v) return v ~= nil and v ~= false and v ~= mmrl.null and v ~= "" and v ~= 0 end

-- _entries: page after page of the list's YouTube links, until a page has none, or only the one page that the link
-- asks for. Links already given (kept one to a line) are not given again, as playlist_from_matches skips them.
local function list_page(t)
  local url, playlist_id, page = t[1], t[2], t[3]
  local single, seen = t[4], t[5]
  local known = {}
  for v in string.gmatch(seen, "[^\n]+") do known[v] = true end
  mmrl.report(playlist_id .. ": Downloading page " .. page)
  local r = mmrl.fetch(mmrl.update_url_query(url, { { "page", page } }),
    { require_ok = true, note = "Unable to download webpage", video_id = playlist_id })
  local videos = mmrl.re_findall([[data-youtube-url="([^"]+)"]], r.body)
  local entries = {}
  for _, v in ipairs(videos) do
    if not known[v] then
      known[v] = true
      seen = seen .. v .. "\n"
      entries[#entries + 1] = { type = "url", url = v, ie = "Youtube" }
    end
  end
  local result = { type = "playlist", entries = entries }
  if not single and #videos > 0 then result.next_page = mmrl.json_encode({ url, playlist_id, page + 1, false, seen }) end
  return result
end

-- The page the link names with ?page=, if it names one.
local function single_page(url)
  local pages = mmrl.parse_qs(url).page
  if type(pages) ~= "table" or #pages == 0 then return nil end
  return mmrl.int_or_none(pages[#pages])
end

local function playlist(VALID, url)
  local m = mmrl.re_match(VALID[1], url)
  if not m then return nil end
  local single = single_page(url)
  if single == mmrl.null then single = nil end
  local first = truthy(single) and single or 1
  return { type = "playlist", id = m.id, next_page = mmrl.json_encode({ url, m.id, first, truthy(single), "" }) }
end

return {
  name = "LastFMPlaylist",
  hosts = { "last.fm", "www.last.fm" },
  urls = VALID,

  extract = function(url) return playlist(VALID, url) end,

  page = function(token)
    local t = mmrl.json_decode(token)
    return list_page(t)
  end,
}
