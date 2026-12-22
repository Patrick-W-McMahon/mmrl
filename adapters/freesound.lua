-- Freesound (freesound.org/people/<user>/sounds/<id>): sounds read from the sound's page, as yt-dlp's
-- FreesoundIE reads them, with the high-quality MP3 beside the preview when the page names the preview.

local VALID = [[https?://(?:www\.)?freesound\.org/people/[^/]+/sounds/(?P<id>[^/]+)]]

return {
  name = "Freesound",
  hosts = { "freesound.org", "www.freesound.org" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local audio_id = m.id

    mmrl.report(audio_id .. ": Downloading webpage")
    local page = mmrl.fetch(url, { require_ok = true, note = "Unable to download webpage", video_id = audio_id }).body

    -- A fatal search names the sound, as yt-dlp's extract() gives the error the id from the URL.
    local function og(prop, name)
      local v = mmrl.og_search_property(prop, page, name, { default = mmrl.null })
      if v == nil or v == mmrl.null then mmrl.fail("Unable to extract " .. name, audio_id, { expected = false }) end
      return v
    end
    local audio_url = og("audio", "song url")
    local title = og("audio:title", "song title")
    local description = mmrl.html_search_regex([[(?s)id=["\']sound_description["\'][^>]*>(.+?)</div>]], page,
      "description", { fatal = false })
    local duration = mmrl.float_or_none(mmrl.get_element_by_class("duration", page), 1000)
    local upload_date = mmrl.unified_strdate(mmrl.get_element_by_id("sound_date", page))
    local uploader = mmrl.og_search_property("audio:artist", page, "uploader", { fatal = false })
    local channels = mmrl.html_search_regex([[Channels</dt><dd>(.+?)</dd>]], page, "channels info", { fatal = false })

    local tags
    local tags_str = mmrl.get_element_by_class("tags", page)
    if tags_str and tags_str ~= "" then tags = mmrl.re_findall([[<a[^>]+>([^<]+)]], tags_str) end

    audio_url = mmrl.re_sub([[^https?://freesound\.org(https?://)]], [[\1]], audio_url)
    local audio_urls = { audio_url }
    if audio_url:find("-lq.mp3", 1, true) then
      audio_urls[2] = audio_url:gsub("%-lq%.mp3", "-hq.mp3")
    end

    local media = {}
    for i, format_url in ipairs(audio_urls) do
      media[i] = { url = format_url, format_note = channels, quality = i - 1, kind = "video" }
    end
    return {
      id = audio_id,
      title = title,
      description = description,
      duration = duration,
      uploader = uploader,
      upload_date = upload_date,
      tags = tags,
      media = media,
    }
  end,
}
