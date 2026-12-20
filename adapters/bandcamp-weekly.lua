-- Bandcamp Weekly shows (bandcamp.com/radio?show=...), as yt-dlp's BandcampWeeklyIE reads them from the player API.

local VALID = [[https?://(?:www\.)?bandcamp\.com/radio/?\?(?:[^#]+&)?show=(?P<id>\d+)]]

local function nn(v)
  if v == mmrl.null then return nil end
  return v
end

local function field(t, key)
  if type(t) ~= "table" then mmrl.fail(key, nil, { expected = false }) end
  local v = t[key]
  if v == nil then error("Bandcamp:weekly: the show has no " .. key) end
  return v
end

return {
  name = "Bandcamp:weekly",
  key = "BandcampWeekly",
  hosts = { "bandcamp.com", "www.bandcamp.com" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local show_id = m.id
    mmrl.report(show_id .. ": Downloading radio show JSON")
    -- json.dumps of {'item_id': int(show_id), 'item_type': 'radio'}.
    local body = '{"item_id": ' .. tostring(mmrl.int_or_none(show_id)) .. ', "item_type": "radio"}'
    local r = mmrl.fetch("https://bandcamp.com/api/player/2/player_data_web", {
      method = "POST", body = body, headers = { ["Content-Type"] = "application/json" },
      require_ok = true, note = "Unable to download JSON metadata", video_id = show_id,
    })
    local ok, data = pcall(mmrl.json_decode, r.body)
    if not ok then mmrl.fail("Failed to parse JSON", show_id, { expected = false }) end
    local show_data = field(data, "tracklist")
    local audio_data = field(show_data, "compiledTrack")
    local stream_url = field(audio_data, "streamUrl")

    local enc = type(stream_url) == "string" and mmrl.parse_qs(stream_url).enc
    local format_id = enc and enc[#enc] or nil
    local encoding, bitrate_str = "", ""
    if format_id then
      local dash = format_id:find("-", 1, true)
      if dash then
        encoding, bitrate_str = format_id:sub(1, dash - 1), format_id:sub(dash + 1)
      else
        encoding = format_id
      end
    end

    local series_title = nn(show_data.subtitle)
    local release_timestamp = mmrl.unified_timestamp(nn(show_data.date))

    local title = mmrl.join_nonempty({ series_title, mmrl.strftime_or_none(release_timestamp, "%Y-%m-%d") }, { delim = ", " })
    return {
      id = show_id,
      episode_id = show_id,
      episode = nn(show_data.title),
      title = title,
      series = series_title,
      thumbnail = mmrl.format_field(show_data, "imageId", "https://f4.bcbits.com/img/%s_0.jpg", { default = mmrl.null }),
      description = nn(show_data.description),
      duration = mmrl.float_or_none(nn(audio_data.duration)),
      release_timestamp = release_timestamp,
      media = {
        {
          kind = "audio",
          url = stream_url,
          format_id = format_id,
          ext = encoding ~= "" and encoding or "mp3",
          acodec = encoding ~= "" and encoding or nil,
          vcodec = "none",
          abr_kbps = mmrl.int_or_none(bitrate_str),
        },
      },
    }
  end,
}
