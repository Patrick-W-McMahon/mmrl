-- Megaphone's podcast player (player.megaphone.fm/<id>): one episode from the player's page, as
-- yt-dlp's MegaphoneIE reads it. Players embedded in other pages are found by generic discovery.

local VALID = [[https?://player\.megaphone\.fm/(?P<id>[A-Z0-9]+)]]

local function val(x)
  if x == mmrl.null then return nil end
  return x
end

return {
  name = "megaphone.fm",
  key = "Megaphone",
  hosts = { "player.megaphone.fm" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local video_id = m.id

    mmrl.report(video_id .. ": Downloading webpage")
    local page = mmrl.fetch(url, { require_ok = true, note = "Unable to download webpage", video_id = video_id }).body

    -- A fatal search names the episode, as yt-dlp's extract() gives the error the id from the URL.
    local function found(v, name)
      if v == nil or v == mmrl.null then mmrl.fail("Unable to extract " .. name, video_id, { expected = false }) end
      return v
    end
    local title = found(mmrl.og_search_property("audio:title", page, nil, { default = mmrl.null }), "OpenGraph audio:title")
    local author = found(mmrl.og_search_property("audio:artist", page, nil, { default = mmrl.null }), "OpenGraph audio:artist")
    local thumbnail = mmrl.og_search_thumbnail(page)

    local episode_json = found(mmrl.search_regex([[(?s)var\s+episode\s*=\s*(\{.+?\});]], page, "episode JSON",
      { default = mmrl.null }), "episode JSON")
    local episode = mmrl.parse_json(mmrl.js_to_json(episode_json), video_id)

    local function key(k)
      local v = type(episode) == "table" and episode ~= mmrl.null and episode[k] or nil
      if v == nil then
        mmrl.fail(video_id .. ": An extractor error has occurred. (caused by KeyError('" .. k .. "'))", nil,
          { expected = false, bare = true })
      end
      return v
    end
    local media_url = mmrl.proto_relative_url(key("mediaUrl"), "https:")
    local duration = key("duration")

    return {
      id = video_id,
      thumbnail = thumbnail,
      title = title,
      creators = (author ~= "") and { author } or nil,
      duration = val(duration),
      media = { { url = media_url, kind = "video" } },
    }
  end,
}
