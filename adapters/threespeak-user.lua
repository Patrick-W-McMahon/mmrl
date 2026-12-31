-- 3Speak channels (3speak.tv/user/<name>): the channel page's videos, as yt-dlp's ThreeSpeakUserIE lists them.

local VALID = { [[https?://(?:www\.)?3speak\.tv/user/(?P<id>[^/$&?#]+)]] }

return {
  name = "ThreeSpeakUser",
  hosts = { "3speak.tv", "www.3speak.tv" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local playlist_id = m.id
    mmrl.report(playlist_id .. ": Downloading webpage")
    local webpage = mmrl.fetch(url, { require_ok = true, note = "Unable to download webpage", video_id = playlist_id }).body
    local entries = {}
    for _, video in ipairs(mmrl.re_findall([[data-payout\s?\=\s?\"([^\"]+)\"]], webpage)) do
      if video ~= "" then
        entries[#entries + 1] = { type = "url", url = "https://3speak.tv/watch?v=" .. video, ie = "ThreeSpeak" }
      end
    end
    return { type = "playlist", id = playlist_id, entries = entries }
  end,
}
