-- Mx3 Volksmusik tracks (volksmusik.mx3.ch/t/<id>): the track's player and download files, each checked with a HEAD request, and what
-- the page and its JSON say of it, as yt-dlp's Mx3VolksmusikIE reads them.

local DOMAIN = "volksmusik.mx3.ch"
local VALID = { [[https?://(?:www\.)?volksmusik\.mx3\.ch/t/(?P<id>\w+)]] }

-- Mx3BaseIE._FORMATS
local FORMATS = {
  { url = "player_asset", format_id = "default", quality = 0 },
  { url = "player_asset?quality=hd", format_id = "hd", quality = 1 },
  { url = "download", format_id = "download", quality = 2 },
  { url = "player_asset?quality=source", format_id = "source", quality = 2 },
}

local function nonnull(v) if v == mmrl.null then return nil end return v end

local function get(obj, k)
  if type(obj) ~= "table" or obj == mmrl.null then return nil end
  return nonnull(obj[k])
end

local function str(v) if type(v) == "string" then return v end return nil end

-- _extract_formats: each file that answers its HEAD request with 200. A 404 is expected and passes quietly.
local function extract_formats(track_id)
  local media = {}
  for _, fmt in ipairs(FORMATS) do
    local format_url = "https://" .. DOMAIN .. "/tracks/" .. track_id .. "/" .. fmt.url
    mmrl.report(track_id .. ": Checking for format " .. fmt.format_id)
    local r = mmrl.fetch(format_url, { method = "HEAD", fatal = false, expected_status = 404,
      note = "Unable to download webpage", video_id = track_id })
    if r and r.status == 200 then
      media[#media + 1] = { kind = "video", url = format_url, format_id = fmt.format_id, quality = fmt.quality,
        ext = mmrl.urlhandle_detect_ext(r) }
    end
  end
  return media
end

-- Python's str.split(", "): empty pieces stay.
local function split(s)
  local out, start = {}, 1
  while true do
    local i = string.find(s, ", ", start, true)
    if not i then out[#out + 1] = string.sub(s, start); return out end
    out[#out + 1] = string.sub(s, start, i - 1)
    start = i + 2
  end
end

-- traverse_obj with get_all=False: the first of the keys whose value passes `test`.
local function first(obj, keys, test)
  for _, k in ipairs(keys) do
    local v = test(get(obj, k))
    if v ~= nil then return v end
  end
  return nil
end

return {
  name = "Mx3Volksmusik",
  hosts = { "volksmusik.mx3.ch", "www.volksmusik.mx3.ch" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local track_id = m.id
    mmrl.report(track_id .. ": Downloading webpage")
    local webpage = mmrl.fetch(url, { require_ok = true, note = "Unable to download webpage", video_id = track_id }).body
    local more_info = mmrl.get_element_by_class("single-more-info", webpage)
    mmrl.report(track_id .. ": Downloading JSON metadata")
    local r = mmrl.fetch("https://" .. DOMAIN .. "/t/" .. track_id .. ".json",
      { require_ok = true, fatal = false, note = "Unable to download JSON metadata", video_id = track_id })
    local data = r and mmrl.parse_json(r.body, track_id, { fatal = false })

    local function info_field(name)
      return mmrl.html_search_regex([[(?s)<dt[^>]*>\s*]] .. name .. [[\s*</dt>\s*<dd[^>]*>(.*?)</dd>]], more_info, name,
        { default = mmrl.null })
    end

    local media = extract_formats(track_id)
    local genre = mmrl.html_search_regex([[<div\b[^>]+class="single-band-genre"[^>]*>([^<]+)</div>]], webpage, "genre",
      { default = mmrl.null })
    local description = info_field("Description")
    local tag = info_field("Tag")
    -- try_call(lambda: ..., list): the second callable is list itself, so a page with no tags gives an empty list.
    local tags = type(tag) == "string" and split(tag) or {}

    return {
      id = track_id,
      media = media,
      genre = genre,
      description = description,
      tags = tags,
      title = str(get(data, "title")),
      artist = first(data, { "performer_name", "artist" }, str),
      album_artist = str(get(data, "artist")),
      composer = str(get(data, "composer_name")),
      thumbnail = first(data, { "picture_url_xlarge", "picture_url" }, mmrl.url_or_none),
    }
  end,
}
