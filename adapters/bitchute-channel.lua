-- BitChute channels and playlists (bitchute.com/channel/<name>, /playlist/<id>), as yt-dlp's
-- BitChuteChannelIE lists them from the old site's pages, 25 videos at a time.

local VALID = [=[https?://(?:(?:www|old)\.)?bitchute\.com/(?P<type>channel|playlist)/(?P<id>[^/?#&]+)]=]
-- The form token the old site's page script sends, which yt-dlp sends as is.
local TOKEN = "zyG6tQcGPE5swyAEFLqKUwMuMMuF6IO2DZ6ZDQjGfsL0e4dcTLwqkTTul05Jdve7"
local PAGE_SIZE = 25
local CLASSES = {
  channel = { container = "channel-videos-container", title = "channel-videos-title", description = "channel-videos-text" },
  playlist = { container = "playlist-video", title = "title", description = "description" },
}

local function make_url(playlist_id, playlist_type)
  return "https://old.bitchute.com/" .. playlist_type .. "/" .. playlist_id .. "/"
end

-- _fetch_page: one page of the list, as the old site's "extend" call gives it.
local function fetch_page(playlist_id, playlist_type, page)
  local playlist_url = make_url(playlist_id, playlist_type)
  mmrl.report(playlist_id .. ": Downloading page " .. page)
  local r = mmrl.fetch(playlist_url .. "extend/", {
    method = "POST",
    body = mmrl.urllib.urlencode({ { "csrfmiddlewaretoken", TOKEN }, { "name", "" }, { "offset", page * PAGE_SIZE } }),
    headers = {
      ["Content-Type"] = "application/x-www-form-urlencoded; charset=UTF-8",
      Referer = playlist_url,
      ["X-Requested-With"] = "XMLHttpRequest",
      Cookie = "csrftoken=" .. TOKEN,
    },
    require_ok = true, note = "Unable to download JSON metadata", video_id = playlist_id,
  })
  local data = mmrl.json_decode(r.body)
  local entries = {}
  if type(data) ~= "table" or not data.success or data.success == mmrl.null then return entries end
  local html = data.html
  if type(html) ~= "string" then html = "" end
  local classes = CLASSES[playlist_type]
  for _, video_html in ipairs(mmrl.get_elements_html_by_class(classes.container, html)) do
    local video_id = mmrl.search_regex([=[<a\s[^>]*\bhref=["']/video/([^"'/]+)]=], video_html, "video id", { default = mmrl.null })
    if video_id ~= mmrl.null and video_id ~= nil then
      entries[#entries + 1] = {
        type = "url", transparent = true, ie = "BitChute",
        url = "https://www.bitchute.com/video/" .. video_id, id = video_id,
        title = mmrl.clean_html(mmrl.get_element_by_class(classes.title, video_html)),
        description = mmrl.clean_html(mmrl.get_element_by_class(classes.description, video_html)),
        duration = mmrl.parse_duration(mmrl.get_element_by_class("video-duration", video_html)),
        view_count = mmrl.parse_count(mmrl.clean_html(mmrl.get_element_by_class("video-views", video_html))),
      }
    end
  end
  return entries
end

-- OnDemandPagedList: a page with fewer than PAGE_SIZE videos is the last.
local function playlist_page(playlist_id, playlist_type, page)
  local entries = fetch_page(playlist_id, playlist_type, page)
  local result = { type = "playlist", entries = entries }
  if #entries >= PAGE_SIZE then result.next_page = playlist_type .. "/" .. (page + 1) .. "/" .. playlist_id end
  return result
end

local function extract(url)
  local m = mmrl.re_match(VALID, url)
  if not m then return nil end
  local playlist_type, playlist_id = m.type, m.id
  mmrl.report(playlist_id .. ": Downloading webpage")
  local webpage = mmrl.fetch(make_url(playlist_id, playlist_type), {
    require_ok = true, note = "Unable to download webpage", video_id = playlist_id,
  }).body

  local result = playlist_page(playlist_id, playlist_type, 0)
  result.id = playlist_id
  result.title = mmrl.html_extract_title(webpage, { default = mmrl.null })
  result.description = mmrl.html_search_meta({ "description", "og:description", "twitter:description" }, webpage, nil,
    { default = mmrl.null })
  result.playlist_count = mmrl.int_or_none(mmrl.html_search_regex([[<span>(\d+)\s+videos?</span>]], webpage,
    "playlist count", { default = mmrl.null }))
  for _, k in ipairs({ "title", "description" }) do
    if result[k] == mmrl.null then result[k] = nil end
  end
  return result
end

local function next_page(token)
  local playlist_type, page, playlist_id = token:match("^(%a+)/(%d+)/(.+)$")
  if not CLASSES[playlist_type] then error("not a BitChute page token") end
  return playlist_page(playlist_id, playlist_type, tonumber(page))
end

return {
  name = "BitChuteChannel",
  hosts = { "bitchute.com", "www.bitchute.com", "old.bitchute.com" },
  urls = { VALID },
  extract = extract,
  page = next_page,
}
