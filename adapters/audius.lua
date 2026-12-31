-- Audius tracks (audius.co/<artist>/<track>): the track's stream from one of the API hosts that Audius lists, as
-- yt-dlp's AudiusIE reads it.

local VALID = { [[(?x)https?://(?:www\.)?(?:audius\.co/(?P<uploader>[\w\d-]+)(?!/album|/playlist)/(?P<title>\S+))]] }

local function nonnull(v) if v == mmrl.null then return nil end return v end

local function is_dict(x) return type(x) == "table" and x ~= mmrl.null and (next(x) == nil or #x == 0) end

local function is_list(x) return type(x) == "table" and x ~= mmrl.null and (next(x) == nil or #x > 0) end

local function get(obj, k) if not is_dict(obj) then return nil end return nonnull(obj[k]) end

local function py_str(v)
  if v == nil or v == mmrl.null then return "None" end
  if v == true then return "True" end
  if v == false then return "False" end
  if math.type(v) == "integer" then return tostring(v) end
  if type(v) == "number" then return mmrl.str_or_none(v) end
  return tostring(v)
end

-- _get_response_data: the response's data, or the API's own message as an expected error.
local function response_data(response)
  if is_dict(response) then
    local data = response.data
    if data ~= nil and data ~= mmrl.null then return data end
    local n = 0
    for _ in pairs(response) do n = n + 1 end
    if n == 1 and response.message ~= nil then
      mmrl.fail("API error: " .. py_str(response.message), FAIL_ID, { expected = true })
    end
  end
  mmrl.fail("Unexpected API response", FAIL_ID, { expected = false })
end

local api_base

-- yt-dlp names an error that gives no id with the link's own id, where its pattern has one (only for an artist).
local FAIL_ID
local URL

-- _select_api_base: one of the API hosts that api.audius.co lists, picked at random as yt-dlp does.
local function select_api_base()
  mmrl.report("Requesting available API hosts")
  local r = mmrl.fetch("https://api.audius.co/", { require_ok = true, note = "Unable to request available API hosts", video_id = FAIL_ID })
  local hosts = response_data(mmrl.parse_json(r.body, FAIL_ID))
  if is_list(hosts) and #hosts > 0 then
    api_base = py_str(hosts[math.random(#hosts)])
    return
  end
  mmrl.fail("Unable to get available API hosts", FAIL_ID, { expected = false })
end

-- _api_request: the API's data for `path`. A host that answers with something other than JSON is reported as such.
local function api_request(path, item_id, note, errnote, expected_status)
  if api_base == nil then select_api_base() end
  mmrl.report((item_id and (item_id .. ": ") or "") .. (note or "Downloading JSON metadata"))
  local r = mmrl.fetch(api_base .. "/v1" .. path, { require_ok = true, expected_status = expected_status,
    note = errnote or "Unable to download JSON metadata", video_id = item_id })
  local ok, response = pcall(mmrl.json_decode, r.body, { strict = false })
  if not ok then mmrl.fail("An error occurred while receiving data. Try again", FAIL_ID, { expected = true }) end
  return response_data(response)
end

-- Python's str.replace: every plain occurrence.
local function replace(s, old, new)
  local out, start = {}, 1
  while true do
    local i, j = string.find(s, old, start, true)
    if not i then out[#out + 1] = string.sub(s, start); break end
    out[#out + 1] = string.sub(s, start, i - 1) .. new
    start = j + 1
  end
  return table.concat(out)
end

-- _prepare_url: Audius drops forward slashes from a title but keeps backslashes, so a slash in the title (from an
-- address bar that turned backslashes into slashes) is sent as an encoded backslash.
local function prepare_url(url, title)
  url = mmrl.urllib.unquote(url)
  title = mmrl.urllib.unquote(title)
  if string.find(title, "/", 1, true) or string.find(title, "%2F", 1, true) then
    local fixed = replace(replace(title, "/", "%5C"), "%2F", "%5C")
    return replace(url, title, fixed)
  end
  return url
end

local function resolve_url(url, item_id)
  return api_request("/resolve?url=" .. url, item_id, nil, nil, 404)
end

local ARTWORK = { ["150x150"] = 150, ["480x480"] = 480, ["1000x1000"] = 1000 }

-- AudiusIE._real_extract: the track's stream and what the API says of it.
local function extract_track(track_id, title)
  local track_data
  if track_id == nil then
    local url = prepare_url(URL, title)
    track_data = resolve_url(url, title)
  else
    title = nil
    track_data = api_request("/tracks/" .. track_id, track_id)
  end
  if not is_dict(track_data) then mmrl.fail("Unexpected API response", FAIL_ID, { expected = false }) end
  local id = nonnull(track_data.id)
  if id == nil then mmrl.fail("Unable to get ID of the track", FAIL_ID, { expected = false }) end
  id = py_str(id)

  local thumbnails = {}
  local artworks = track_data.artwork
  if is_dict(artworks) then
    for _, quality_key in ipairs(mmrl.keys(artworks)) do
      local thumbnail_url = mmrl.url_or_none(artworks[quality_key])
      if thumbnail_url then
        thumbnails[#thumbnails + 1] = { url = thumbnail_url, preference = ARTWORK[quality_key] }
      end
    end
  end

  local user = get(track_data, "user")
  local name = get(user, "name")
  local result_title = title
  if track_data.title ~= nil then result_title = nonnull(track_data.title) end
  return {
    id = id,
    title = result_title,
    media = { { kind = "video", url = api_base .. "/v1/tracks/" .. id .. "/stream", ext = "mp3" } },
    single_format = true,
    description = get(track_data, "description"),
    duration = get(track_data, "duration"),
    track = get(track_data, "title"),
    artist = type(name) == "string" and name or nil,
    genre = get(track_data, "genre"),
    thumbnails = thumbnails,
    view_count = get(track_data, "play_count"),
    like_count = get(track_data, "favorite_count"),
    repost_count = get(track_data, "repost_count"),
  }
end

return {
  name = "Audius",
  hosts = { "audius.co", "www.audius.co" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    URL = url
    return extract_track(nil, m.title)
  end,
}
