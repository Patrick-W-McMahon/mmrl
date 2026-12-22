-- The Hype Machine (hypem.com/track/<id>): tracks from the track's page and the site's source API, as
-- yt-dlp's HypemIE reads them.

local VALID = [[https?://(?:www\.)?hypem\.com/track/(?P<id>[0-9a-z]{5})]]

local function val(x)
  if x == mmrl.null then return nil end
  return x
end

return {
  name = "Hypem",
  hosts = { "hypem.com", "www.hypem.com" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local url_id = m.id

    -- A missing key or list item ends the discovery as yt-dlp's KeyError or IndexError does.
    local function key(t, k)
      local v = type(t) == "table" and t ~= mmrl.null and t[k] or nil
      if v == nil then
        -- yt-dlp wraps a KeyError, but a list index out of range ends the run as Python's own error.
        if type(k) == "number" then mmrl.fail("list index out of range", nil, { bare = true }) end
        mmrl.fail(url_id .. ": An extractor error has occurred. (caused by KeyError('" .. k .. "'))", nil,
          { expected = false, bare = true })
      end
      return v
    end

    mmrl.report(url_id .. ": Downloading webpage")
    local page = mmrl.fetch(url, { require_ok = true, note = "Unable to download webpage", video_id = url_id }).body
    local data = mmrl.html_search_regex([[(?s)<script\s+type="application/json"\s+id="displayList-data">(.+?)</script>]],
      page, "tracks", { default = mmrl.null })
    if data == nil or data == mmrl.null then
      mmrl.fail("Unable to extract tracks", url_id, { expected = false })
    end
    local track = key(key(mmrl.parse_json(data, url_id), "tracks"), 1)

    local track_id = key(track, "id")
    local title = key(track, "song")

    mmrl.report(tostring(track_id) .. ": Downloading metadata")
    local r = mmrl.fetch(string.format("http://hypem.com/serve/source/%s/%s", mmrl.str_or_none(track_id),
      mmrl.str_or_none(key(track, "key"))), {
      headers = { ["Content-Type"] = "application/json" }, require_ok = true,
      note = "Unable to download JSON metadata", video_id = tostring(track_id),
    })
    local final_url = key(mmrl.parse_json(r.body, tostring(track_id)), "url")

    return {
      id = track_id,
      title = val(title),
      uploader = val(track.artist),
      duration = mmrl.int_or_none(val(track.time)),
      timestamp = mmrl.int_or_none(val(track.ts)),
      track = val(title),
      single_format = true,
      media = { { url = final_url, ext = "mp3", kind = "video" } },
    }
  end,
}
