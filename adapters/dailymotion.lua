-- Dailymotion videos and live streams (dailymotion.com/video/<id>, dai.ly/<id>, the player
-- and embed pages, lequipe.fr), as yt-dlp's DailymotionIE reads them: the media from
-- Dailymotion's GraphQL API, with an access token it asks for, and the formats, subtitles
-- and thumbnails from the player's metadata.
--
-- yt-dlp first asks for the HLS manifest with made-up headers, to get past Dailymotion's
-- blocking, then twice more with browser impersonation. mmrl does neither: it asks once, as
-- usual, and when that fails says what yt-dlp says when it has no impersonation target.
-- A geo-restricted video is reported as yt-dlp reports it with --no-geo-bypass: mmrl does
-- not fake an address from an allowed country.

local NAME = "dailymotion"

-- yt-dlp's _VALID_URL. The user adapter (dailymotion-user.lua) leaves the player pages to it.
local VALID = [=[(?ix)
                    (?:https?:)?//
                    (?:
                        dai\.ly/|
                        (?:
                            (?:(?:www|touch|geo)\.)?dailymotion\.[a-z]{2,3}|
                            (?:www\.)?lequipe\.fr
                        )/
                        (?:
                            swf/(?!video)|
                            (?:(?:crawler|embed|swf)/)?video/|
                            player(?:/[\da-z]+)?\.html\?(?:video|(?P<is_playlist>playlist))=
                        )
                    )
                    (?P<id>[^/?_&#]+)(?:[\w-]*\?playlist=(?P<playlist_id>x[0-9a-z]+))?
    ]=]

-- Dailymotion has a site in many countries; these are the ones mmrl knows.
local TLDS = { "com", "fr", "de", "es", "it", "pl", "nl", "be", "ch", "at", "pt", "br", "mx", "ar", "in", "jp",
  "kr", "ru", "tr", "ca", "us", "co", "ro", "gr" }
local HOSTS = { "dai.ly", "lequipe.fr", "www.lequipe.fr" }
for _, tld in ipairs(TLDS) do
  for _, sub in ipairs({ "", "www.", "touch.", "geo." }) do HOSTS[#HOSTS + 1] = sub .. "dailymotion." .. tld end
end

local function tbl(v)
  if type(v) == "table" and v ~= mmrl.null then return v end
  return nil
end

local function str(v)
  if type(v) == "string" then return v end
  return nil
end

-- Python's truth value, for the values JSON gives.
local function truthy(v)
  if v == nil or v == mmrl.null or v == false or v == "" or v == 0 then return false end
  if type(v) == "table" then return next(v) ~= nil end
  return true
end

-- The shared part of yt-dlp's DailymotionBaseInfoExtractor: the family filter cookie, the
-- access token and the GraphQL call.
local GRAPHQL = "https://graphql.api.dailymotion.com/"
local authorization

local function cookie(name)
  local v = mmrl.get_cookies("https://www.dailymotion.com/")[name]
  if v == "" then return nil end
  return v
end

local family_filter = false

local function initialize()
  local ff = cookie("ff")
  if ff then family_filter = ff == "on" else family_filter = mmrl.age_restricted(18) end
  mmrl.set_cookie("www.dailymotion.com", "ff", family_filter and "on" or "off")
end

local function form_value(s)
  return (mmrl.urllib.quote(s, " "):gsub(" ", "+"))
end

local function get_token(xid)
  local token = cookie("access_token") or cookie("client_token")
  if token then return token end
  local form = "client_id=f1a362d288c1b98099c7&client_secret=eea605b96e01c796ff369935357eca920c5da4c5"
  local username, password = mmrl.login_info()
  if username then
    form = form .. "&grant_type=password&password=" .. form_value(password or "") .. "&username=" .. form_value(username)
  else
    form = form .. "&grant_type=client_credentials"
  end
  mmrl.report("Downloading Access Token")
  local r = mmrl.fetch(GRAPHQL .. "oauth/token", {
    method = "POST", body = form, headers = { ["Content-Type"] = "application/x-www-form-urlencoded" },
    require_ok = true, expected_status = 400, note = "Unable to download JSON metadata", video_id = xid,
  })
  local data = mmrl.json_decode(r.body)
  if r.status == 400 then mmrl.fail(tostring(data.error_description), xid) end
  token = data.access_token
  mmrl.set_cookie("www.dailymotion.com", username and "access_token" or "client_token", token)
  return token
end

local function call_api(object_type, xid, fields, note, extra)
  if not authorization then authorization = "Bearer " .. get_token(xid) end
  local query = "{\n  " .. object_type .. '(xid: "' .. xid .. '"' .. (extra and (", " .. extra) or "") .. ") {\n    " ..
    fields .. "\n  }\n}"
  mmrl.report(xid .. ": " .. note)
  local r = mmrl.fetch(GRAPHQL, {
    method = "POST", body = mmrl.json_encode({ query = query }),
    headers = { ["Content-Type"] = "application/json", Origin = "https://www.dailymotion.com", Authorization = authorization },
    require_ok = true, note = "Unable to download JSON metadata", video_id = xid,
  })
  local resp = mmrl.json_decode(r.body)
  local obj = (tbl(resp.data) or {})[object_type]
  if not truthy(obj) then
    local err = (tbl((tbl(resp.errors) or {})[1]) or {}).message
    mmrl.fail(tostring(err), xid)
  end
  return obj
end

local COMMON_MEDIA_FIELDS = "description\n      geoblockedCountries {\n        allowed\n      }\n      xid"
local MEDIA_FIELDS = "... on Video {\n      " .. COMMON_MEDIA_FIELDS ..
  "\n      stats {\n        likes {\n          total\n        }\n        views {\n          total\n        }\n      }\n    }\n" ..
  "    ... on Live {\n      " .. COMMON_MEDIA_FIELDS .. "\n      audienceCount\n      isOnAir\n    }"

local IMPERSONATION_ERROR = "The extractor is attempting impersonation, but none of these impersonate targets are " ..
  "available: firefox. See  https://github.com/yt-dlp/yt-dlp#impersonation  for information on installing the " ..
  "required dependencies"

-- yt-dlp's _extract_dailymotion_m3u8_formats_and_subtitles, without the made-up headers and
-- the impersonation: when the manifest cannot be read, yt-dlp's notes for its retries and
-- its error for a missing impersonation target, which becomes the video's error if it has
-- no other formats.
local function m3u8(url, video_id, live)
  mmrl.report(video_id .. ": Downloading m3u8 information")
  local ok, r = pcall(mmrl.fetch, url)
  if not ok or r.status < 200 or r.status >= 300 then
    mmrl.report(video_id .. ": Retrying m3u8 download with Chrome impersonation")
    mmrl.report(video_id .. ": Retrying m3u8 download with Firefox impersonation")
    return {}, {}, IMPERSONATION_ERROR
  end
  local formats, subs = mmrl.m3u8_formats(r.body, url, { id = "hls", ext = "mp4", live = live })
  return formats or {}, subs or {}, nil
end

local function extract(url)
  local m = mmrl.re_match(VALID, url)
  local video_id, playlist_id = m.id, m.playlist_id
  if m.is_playlist and m.is_playlist ~= mmrl.null then
    -- player.html?playlist=<id>: the id is the playlist's.
    playlist_id = video_id
    video_id = nil
  end
  if playlist_id == mmrl.null then playlist_id = nil end

  if mmrl.yes_playlist(playlist_id, video_id) then
    return { type = "url", url = "http://www.dailymotion.com/playlist/" .. playlist_id, ie = "dailymotion:playlist", id = playlist_id }
  end

  local password = mmrl.video_password()
  local media = call_api("media", video_id, MEDIA_FIELDS, "Downloading media JSON metadata",
    password and ('password: "' .. password .. '"') or nil)
  local xid = media.xid

  mmrl.report(xid .. ": Downloading metadata JSON")
  local r = mmrl.fetch("https://www.dailymotion.com/player/metadata/video/" .. xid .. "?app=com.dailymotion.neon", {
    require_ok = true, note = "Unable to download JSON metadata", video_id = xid,
  })
  local metadata = mmrl.json_decode(r.body)

  local err = tbl(metadata.error)
  if truthy(metadata.error) and err then
    local title = str(err.title) or tostring(err.raw_message)
    if err.code == "DM007" then
      local allowed = (tbl(tbl(media.geoblockedCountries) or {}) or {}).allowed
      mmrl.geo_restricted(title, video_id, { countries = tbl(allowed) })
    end
    mmrl.fail(NAME .. " said: " .. title, video_id)
  end

  local title = metadata.title
  local is_live = media.isOnAir
  if is_live == mmrl.null then is_live = nil end
  local formats = {}
  local subtitles = mmrl.ordered()
  local expected_error

  for _, quality in ipairs(mmrl.keys(metadata.qualities)) do
    for _, item in ipairs(metadata.qualities[quality]) do
      local media_url, media_type = str(item.url), item.type
      if media_url and media_type ~= "application/vnd.lumberjack.manifest" then
        if media_type == "application/x-mpegURL" then
          local fmts, subs
          fmts, subs, expected_error = m3u8(media_url, video_id, is_live == true)
          for _, f in ipairs(fmts) do formats[#formats + 1] = f end
          for _, lang in ipairs(mmrl.keys(subs)) do
            local have = subtitles[lang] or {}
            for _, s in ipairs(subs[lang]) do have[#have + 1] = s end
            subtitles[lang] = have
          end
        else
          local f = { kind = "video", url = media_url, format_id = "http-" .. quality }
          local g = mmrl.re_search([[/H264-(\d+)x(\d+)(?:-(60)/)?]], media_url)
          if g then
            f.width, f.height = mmrl.int_or_none(g[1]), mmrl.int_or_none(g[2])
            if g[3] and g[3] ~= mmrl.null then f.fps = mmrl.int_or_none(g[3]) end
          end
          formats[#formats + 1] = f
        end
      end
    end
  end

  if #formats == 0 and expected_error then mmrl.raise_no_formats(expected_error, nil, { temp_id = video_id }) end

  for _, f in ipairs(formats) do
    f.url = f.url:match("^[^#]*")
    if not truthy(f.fps) and f.format_id and f.format_id:sub(-3) == "@60" then f.fps = 60 end
  end

  local data = tbl(tbl(metadata.subtitles) or {})
  data = data and tbl(data.data)
  if data and (next(data) == nil or data[1] == nil) then
    for _, lang in ipairs(mmrl.keys(data)) do
      local list = {}
      for _, u in ipairs((tbl(data[lang]) or {}).urls or {}) do list[#list + 1] = { url = u } end
      subtitles[lang] = list
    end
  end

  local thumbnails = {}
  for _, key in ipairs({ "posters", "thumbnails" }) do
    local d = tbl(metadata[key])
    if d and d[1] == nil then
      for _, k in ipairs(mmrl.keys(d)) do
        local u = mmrl.url_or_none(d[k])
        if u then thumbnails[#thumbnails + 1] = { height = mmrl.int_or_none(k), id = k, url = d[k] } end
      end
    end
  end

  local owner = tbl(metadata.owner) or {}
  local stats = tbl(media.stats) or {}
  local function count(name)
    local s = tbl(stats[name .. "s"])
    return s and mmrl.int_or_none(s.total) or nil
  end
  local view_count = count("view")
  if not truthy(view_count) then view_count = mmrl.int_or_none(media.audienceCount) end
  local duration = mmrl.int_or_none(metadata.duration)
  if duration == 0 then duration = nil end
  local uploader_id = owner.id
  if not truthy(uploader_id) then uploader_id = metadata.screenname end

  return {
    id = video_id,
    title = title,
    description = mmrl.clean_html(str(media.description)),
    thumbnails = thumbnails,
    duration = duration,
    timestamp = mmrl.int_or_none(metadata.created_time),
    uploader = str(owner.screenname),
    uploader_id = str(uploader_id),
    age_limit = truthy(metadata.explicit) and 18 or 0,
    tags = tbl(metadata.tags),
    view_count = view_count,
    like_count = count("like"),
    media = formats,
    subtitles = subtitles,
    live_status = is_live == true and "is_live" or nil,
  }
end

return {
  name = NAME,
  hosts = HOSTS,
  urls = { VALID },
  netrc_machine = "dailymotion",
  -- yt-dlp signs in when it asks for the access token, not before.
  login = function() end,
  initialize = initialize,
  extract = extract,
}
