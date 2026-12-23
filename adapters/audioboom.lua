-- Audioboom (audioboom.com/posts/<id>): podcast episodes from the player data in the episode's page, with
-- the page's meta tags where the player data says nothing, as yt-dlp's AudioBoomIE reads them.

local VALID = [[https?://(?:www\.)?audioboom\.com/(?:boos|posts)/(?P<id>[0-9]+)]]

-- Python's truth test of a JSON value.
local function truthy(x)
  return x ~= nil and x ~= mmrl.null and x ~= false and x ~= "" and x ~= 0
    and not (type(x) == "table" and next(x) == nil)
end

local function is_dict(x) return type(x) == "table" and x ~= mmrl.null and #x == 0 end

-- Python's a or b: a when it is true, else what b gives.
local function either(a, b)
  if truthy(a) then return a end
  local v = b()
  if v == mmrl.null then return nil end
  return v
end

return {
  name = "AudioBoom",
  hosts = { "audioboom.com", "www.audioboom.com" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local video_id = m.id

    mmrl.report(video_id .. ": Downloading webpage")
    local page = mmrl.fetch("https://audioboom.com/posts/" .. video_id,
      { require_ok = true, note = "Unable to download webpage", video_id = video_id }).body

    local store = mmrl.search_json([=[data-react-class="V5DetailPagePlayer"\s*data-react-props=["\']]=], page,
      "clip store", { video_id = video_id, fatal = false, transform_source = mmrl.html_unescape })
    local clip = {}
    if is_dict(store) and type(store.clips) == "table" and store.clips ~= mmrl.null and is_dict(store.clips[1]) then
      clip = store.clips[1]
    end

    local media_url = either(clip.clipURLPriorToLoading, function()
      local v = mmrl.og_search_property("audio", page, "audio url", { default = mmrl.null })
      if v == nil or v == mmrl.null then mmrl.fail("Unable to extract audio url", video_id, { expected = false }) end
      return v
    end)
    local title = either(clip.title, function()
      return mmrl.html_search_meta({ "og:title", "og:audio:title", "audio_title" }, page)
    end)
    local description = either(clip.description, function()
      local formatted = clip.formattedDescription
      local cleaned = (type(formatted) == "string") and mmrl.clean_html(formatted) or nil
      if truthy(cleaned) then return cleaned end
      return mmrl.og_search_description(page)
    end)
    local duration = mmrl.float_or_none(either(clip.duration, function()
      return mmrl.html_search_meta("weibo:audio:duration", page)
    end))
    local uploader = either(clip.author, function()
      return mmrl.html_search_meta({ "og:audio:artist", "twitter:audio:artist_name", "audio_artist" }, page, "uploader")
    end)
    local uploader_url = either(clip.author_url, function()
      return mmrl.html_search_regex([[<div class="avatar flex-shrink-0">\s*<a href="(?P<uploader_url>http[^"]+)"]], page,
        "uploader url", { fatal = false })
    end)

    return {
      id = video_id,
      title = title,
      description = description,
      duration = duration,
      uploader = uploader,
      uploader_url = uploader_url,
      single_format = true,
      media = { { url = media_url, kind = "video" } },
    }
  end,
}
