-- Bandcamp artist and label pages (artist.bandcamp.com, artist.bandcamp.com/music), as yt-dlp's
-- BandcampUserIE lists the albums and tracks on them.

local VALID = [[https?://(?!www\.)(?P<id>[^.]+)\.bandcamp\.com(?:/music)?/?(?:[#?]|$)]]

-- BandcampBaseIE._download_webpage, without the impersonated retry (see bandcamp.lua).
local function download_webpage(url, video_id)
  mmrl.report(video_id .. ": Downloading webpage")
  local page = mmrl.fetch(url, { require_ok = true, note = "Unable to download webpage", video_id = video_id })
  if mmrl.html_extract_title(page.body) == "Client Challenge" then
    mmrl.fail("The extractor is attempting impersonation, but no impersonate target is available. See  " ..
      "https://github.com/yt-dlp/yt-dlp#impersonation  for information on installing the required dependencies", video_id)
  end
  return page
end

local function items(webpage)
  local out = mmrl.re_findall([=[<li data-item-id=["\'][^>]+>\s*<a href=["\'](?![^"\'/]*?/merch)([^"\']+)]=], webpage)
  if #out == 0 then
    out = mmrl.re_findall([=[<div[^>]+trackTitle["\'][^"\']+["\']([^"\']+)]=], webpage)
  end
  local grid = mmrl.get_element_html_by_id("music-grid", webpage)
  if grid then
    local client_items = mmrl.extract_attributes(grid)["data-client-items"]
    if type(client_items) == "string" then
      local ok, list = pcall(mmrl.json_decode, client_items)
      if not ok then error("Bandcamp:user: data-client-items is not JSON: " .. tostring(list)) end
      if type(list) == "table" then
        for _, item in ipairs(list) do
          if type(item) == "table" and type(item.page_url) == "string" then out[#out + 1] = item.page_url end
        end
      end
    end
  end
  return out
end

return {
  name = "Bandcamp:user",
  key = "BandcampUser",
  hosts = { "*.bandcamp.com" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local uploader = m.id
    local webpage = download_webpage(url, uploader).body

    -- playlist_from_matches: each URL once, in the order found, with no extractor named.
    local entries, seen = {}, {}
    for _, item in ipairs(items(webpage)) do
      local entry_url = mmrl.urljoin(url, item)
      local key = entry_url == nil and "\0" or entry_url
      if not seen[key] then
        seen[key] = true
        if entry_url then entries[#entries + 1] = { type = "url", url = entry_url, ie = false } end
      end
    end
    return {
      type = "playlist",
      id = uploader,
      title = "Discography of " .. uploader,
      entries = entries,
    }
  end,
}
