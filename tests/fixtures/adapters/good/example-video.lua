-- Adapter for the synthetic video.example.com site used by MMRL's tests.
-- It shows the parts most adapters use: matching the URL, fetching pages,
-- reading HTML attributes, decoding JSON and resolving relative links.

local function attr(tag, name)
  local value = tag:match(name:gsub("%p", "%%%0") .. '="([^"]*)"')
  return value and mmrl.html_unescape(value)
end

return {
  name = "example-video",
  hosts = { "video.example.com", "*.video.example.com" },

  extract = function(url)
    if url:match("/nothing$") then
      mmrl.returned_nothing()
    end
    local id = url:match("^https?://[^/]+/watch/(%d+)")
    if not id then
      return nil
    end

    local page = mmrl.fetch(url)
    if page.status ~= 200 then
      return nil
    end

    local media = {}
    for tag in page.body:gmatch("<source[^>]*>") do
      local src = attr(tag, "src")
      if src then
        media[#media + 1] = {
          kind = "video",
          url = mmrl.resolve_url(page.url, src),
          format_id = attr(tag, "data-format"),
          mime_type = attr(tag, "type"),
          width = tonumber(attr(tag, "data-width")),
          height = tonumber(attr(tag, "data-height")),
        }
      end
    end

    local api = mmrl.fetch(mmrl.resolve_url(page.url, "/api/player/" .. id .. ".json"))
    if api.status == 200 then
      local info = mmrl.json_decode(api.body)
      for _, track in ipairs(info.audio or {}) do
        media[#media + 1] = {
          kind = "audio",
          url = mmrl.resolve_url(page.url, track.src),
          format_id = "audio-" .. track.kbps,
          ext = track.ext,
          bitrate_kbps = track.kbps,
        }
      end
      if info.chapters ~= mmrl.null then
        error("expected chapters to be JSON null")
      end
    end

    local poster = page.body:match("<video[^>]*>")
    poster = poster and attr(poster, "poster")
    if poster then
      media[#media + 1] = { kind = "image", url = mmrl.resolve_url(page.url, poster), format_id = "poster" }
    end

    local title = page.body:match('<meta property="og:title" content="([^"]*)"')
    return { title = title and mmrl.html_unescape(title), media = media }
  end,
}
