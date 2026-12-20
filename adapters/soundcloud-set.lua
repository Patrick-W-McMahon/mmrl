-- SoundCloud sets (soundcloud.com/<user>/sets/<set>), as yt-dlp's SoundcloudSetIE lists their
-- tracks for soundcloud.lua.

-- The part every SoundCloud adapter shares, as yt-dlp's SoundcloudBaseIE: the client id the
-- site's scripts carry, the API calls made with it, sign-in by token and the artwork sizes.
-- Each adapter runs in its own Lua state, so every soundcloud*.lua file but
-- soundcloud-embed.lua carries this same block; keep the copies the same.

local API_V2_BASE = "https://api-v2.soundcloud.com/"
local BASE_URL = "https://soundcloud.com/"
local VERIFY_AUTH_TOKEN = "https://api-auth.soundcloud.com/connect/session?client_id="

local client_id
-- yt-dlp's _HEADERS: the Authorization header once a token is verified.
local auth_headers = {}

local function nn(v)
  if v == mmrl.null then return nil end
  return v
end

local function str(v)
  if type(v) == "string" then return v end
  return nil
end

local function tbl(v)
  if type(v) == "table" and v ~= mmrl.null then return v end
  return nil
end

local function truthy(v)
  if v == nil or v == mmrl.null or v == false or v == 0 or v == "" then return false end
  if type(v) == "table" then return next(v) ~= nil end
  return true
end

local function headers_copy()
  local h = {}
  for k, v in pairs(auth_headers) do h[k] = v end
  return h
end

-- _store_client_id: kept in the cache for the next run.
local function store_client_id(id)
  mmrl.cache_store("soundcloud", "client_id", id)
end

-- _update_client_id: the main page's scripts, last first, until one names the client id.
local function update_client_id()
  mmrl.report("Downloading main page")
  local page = mmrl.fetch("https://soundcloud.com/", { require_ok = true, note = "Unable to download webpage" })
  local srcs = mmrl.re_findall([=[<script[^>]+src="([^"]+)"]=], page.body)
  for i = #srcs, 1, -1 do
    mmrl.report("Downloading JS asset")
    local r = mmrl.fetch(srcs[i], { fatal = false })
    if r and r.body ~= "" then
      local id = mmrl.search_regex([=[client_id\s*:\s*"([0-9a-zA-Z]{32})"]=], r.body, "client id", { default = mmrl.null })
      if id ~= nil and id ~= mmrl.null then
        client_id = id
        store_client_id(id)
        return
      end
    end
  end
  mmrl.fail("Unable to extract client id", nil, { expected = false })
end

-- _initialize_pre_login: the cached client id, or a new one.
local function ensure_client_id()
  if client_id then return end
  local cached = mmrl.cache_load("soundcloud", "client_id")
  if type(cached) == "number" and cached ~= 0 then cached = tostring(cached) end
  if type(cached) == "string" and cached ~= "" then
    client_id = cached
    return
  end
  update_client_id()
end

-- yt-dlp's update_url_query with the client id: kept where the query already has it, else last.
local function with_client_id(url, query)
  local pairs_list, seen = {}, false
  for _, kv in ipairs(query or {}) do
    if kv[1] == "client_id" then
      pairs_list[#pairs_list + 1] = { "client_id", client_id }
      seen = true
    else
      pairs_list[#pairs_list + 1] = kv
    end
  end
  if not seen then pairs_list[#pairs_list + 1] = { "client_id", client_id } end
  return mmrl.update_url_query(url, pairs_list)
end

-- _call_api: the JSON, or nil and the response the API refused. A 401 or 403 on the first
-- try means the client id is stale: get a new one and ask again, as yt-dlp does.
-- impersonate: the request would like a browser's TLS, which mmrl only warns about.
local function call_api(url, video_id, note, query, impersonate)
  note = note or "Downloading JSON metadata"
  for attempt = 1, 2 do
    if video_id then mmrl.report(video_id .. ": " .. note) else mmrl.report(note) end
    local r = mmrl.fetch(with_client_id(url, query), { headers = headers_copy(), impersonate = impersonate or nil })
    if r.status >= 200 and r.status < 300 then
      return mmrl.json_decode(r.body)
    end
    if attempt == 1 and (r.status == 401 or r.status == 403) then
      store_client_id(nil)
      update_client_id()
    else
      return nil, r
    end
  end
end

local function api_error(r, video_id, fatal)
  return mmrl.http_error(r, { note = "Unable to download JSON metadata", video_id = video_id, fatal = fatal })
end

local function call_api_or_fail(url, video_id, note, query, impersonate)
  local data, r = call_api(url, video_id, note, query, impersonate)
  if r then api_error(r, video_id) end
  return data
end

-- _verify_oauth_token
local function verify_oauth_token(token)
  mmrl.report("Verifying login token...")
  local r = mmrl.fetch(VERIFY_AUTH_TOKEN .. client_id, {
    method = "POST",
    body = mmrl.json_encode({ session = { access_token = token } }),
    headers = { ["Content-Type"] = "application/x-www-form-urlencoded" },
    fatal = false,
  })
  if r then
    auth_headers.Authorization = "OAuth " .. token
    mmrl.report("Logging in")
  else
    mmrl.warn("Provided authorization token is invalid. Continuing as guest")
  end
end

-- _perform_login: an OAuth token given as the password of the user "oauth".
local function login(username, password)
  ensure_client_id()
  if username ~= "oauth" then
    mmrl.fail('Login using username and password is not currently supported. ' ..
      'Use "--username oauth --password <oauth_token>" to login using an oauth token, ' ..
      'or else ' .. mmrl.login_hint("cookies"))
  end
  if next(auth_headers) then return end
  verify_oauth_token(password or "")
end

-- _initialize_pre_login and _real_initialize: the client id, then a token from the
-- oauth_token cookie when no sign-in gave one.
local function initialize()
  ensure_client_id()
  if next(auth_headers) then return end
  local token = mmrl.get_cookies(BASE_URL).oauth_token
  if token and token ~= "" then verify_oauth_token(token) end
end

local IMAGE_REPL_RE = [=[-[0-9a-z]+\.(?P<ext>jpg|png)]=]
local ARTWORK_MAP = {
  { "mini", 16 }, { "tiny", 20 }, { "small", 32 }, { "badge", 47 }, { "t67x67", 67 },
  { "large", 100 }, { "t300x300", 300 }, { "crop", 400 }, { "t500x500", 500 }, { "original", 0 },
}

-- _extract_thumbnails: every size the artwork (or else the uploader's avatar) comes in.
local function extract_thumbnails(info)
  local artwork_url = mmrl.url_or_none(nn(info.artwork_url))
  local user = tbl(info.user) or {}
  local thumbnail_url = artwork_url or mmrl.url_or_none(nn(user.avatar_url))
  if not thumbnail_url then return nil end
  local m = mmrl.re_search(IMAGE_REPL_RE, thumbnail_url)
  if not m then return { { url = thumbnail_url } } end
  local thumbnails = {}
  for _, entry in ipairs(ARTWORK_MAP) do
    local image_id, size = entry[1], entry[2]
    -- SoundCloud serves JPEG whatever the URL says, except for the original.
    local ext = image_id == "original" and m.ext or "jpg"
    local thumbnail = { id = image_id, url = mmrl.re_sub(IMAGE_REPL_RE, "-" .. image_id .. "." .. ext, thumbnail_url) }
    if image_id == "tiny" and not artwork_url then
      size = 18
    elseif image_id == "original" then
      thumbnail.preference = 10
      mmrl.report(mmrl.str_or_none(info.id) .. ": Checking thumbnail extension")
      local r = mmrl.fetch(thumbnail.url, { method = "HEAD", fatal = false, warn = false, headers = headers_copy() })
      if not r then
        ext = ext == "png" and "jpg" or "png"
        thumbnail.url = mmrl.re_sub(IMAGE_REPL_RE, "-" .. image_id .. "." .. ext, thumbnail_url)
      end
    end
    if size ~= 0 then
      thumbnail.width = size
      thumbnail.height = size
    end
    thumbnails[#thumbnails + 1] = thumbnail
  end
  return thumbnails
end

-- _TAGS_RE: quoted tags keep their spaces.
local function tags_of(tag_list)
  if type(tag_list) ~= "string" then return nil end
  local tags = {}
  for _, groups in ipairs(mmrl.re_findall([=["([^"]+)"|([^ ]+)]=], tag_list)) do
    for _, g in ipairs(groups) do
      if g ~= "" then tags[#tags + 1] = g end
    end
  end
  if #tags == 0 then return nil end
  return tags
end

-- ('x', {str}, filter, all, filter): a list of the one value, or nothing.
local function one_list(v)
  if type(v) == "string" and v ~= "" then return { v } end
  return nil
end
-- (end of the shared block)

local function timestamp_of(v) return str(v) and mmrl.unified_timestamp(v) or nil end

-- SoundcloudPlaylistBaseIE._extract_set: a set's tracks as entries for soundcloud.lua, with
-- the set's album fields on each.
local function extract_set(playlist, token)
  local playlist_id = mmrl.str_or_none(playlist.id)
  local tracks = tbl(playlist.tracks) or {}
  local all_linked = true
  for _, t in ipairs(tracks) do
    if not truthy(tbl(t) and t.permalink_url) then all_linked = false end
  end
  if not all_linked and token then
    local ids = {}
    for _, t in ipairs(tracks) do ids[#ids + 1] = mmrl.str_or_none(nn(tbl(t) and t.id)) or "None" end
    tracks = tbl(call_api_or_fail(API_V2_BASE .. "tracks", playlist_id, "Downloading tracks", {
      { "ids", table.concat(ids, ",") }, { "playlistId", playlist_id }, { "playlistSecretToken", token },
    })) or {}
  end
  local user = tbl(playlist.user) or {}
  -- ('set_type', {str}, {lambda x: x or 'playlist'}), which yt-dlp's traverse_obj gives as
  -- "playlist" for a set_type that is missing or not text too.
  local album_type = str(playlist.set_type)
  if not album_type or album_type == "" then album_type = "playlist" end
  local album_info = {
    album = str(playlist.title),
    album_artist = str(user.username),
    album_type = album_type,
  }
  local entries = {}
  for _, track in ipairs(tracks) do
    if tbl(track) then
      local track_id = mmrl.str_or_none(nn(track.id))
      local url = nn(track.permalink_url)
      if not truthy(url) then
        url = nil
        if track_id then
          url = API_V2_BASE .. "tracks/" .. track_id
          if token then url = url .. "?secret_token=" .. token end
        end
      end
      if url then
        entries[#entries + 1] = {
          type = "url", transparent = true, ie = "soundcloud", url = url, id = track_id,
          album = album_info.album, album_artist = album_info.album_artist, album_type = album_info.album_type,
        }
      end
    end
  end
  local release_timestamp = timestamp_of(playlist.release_date)
  if release_timestamp == nil then release_timestamp = timestamp_of(playlist.published_at) end
  return {
    type = "playlist",
    entries = entries,
    id = playlist_id,
    title = str(playlist.title),
    description = str(playlist.description),
    album = album_info.album,
    album_artist = album_info.album_artist,
    album_type = album_info.album_type,
    uploader = str(user.username),
    uploader_id = mmrl.str_or_none(nn(user.id)),
    uploader_url = mmrl.url_or_none(nn(user.permalink_url)),
    timestamp = timestamp_of(playlist.created_at),
    release_timestamp = release_timestamp,
    modified_timestamp = timestamp_of(playlist.last_modified),
    duration = mmrl.float_or_none(nn(playlist.duration), 1000),
    license = str(playlist.license),
    like_count = mmrl.int_or_none(nn(playlist.likes_count)),
    repost_count = mmrl.int_or_none(nn(playlist.reposts_count)),
    genres = one_list(playlist.genre),
    tags = tags_of(playlist.tag_list),
    thumbnails = extract_thumbnails(playlist),
  }
end

local VALID = [=[https?://(?:(?:www|m)\.)?soundcloud\.com/(?P<uploader>[\w\d-]+)/sets/(?P<slug_title>[:\w\d-]+)(?:/(?P<token>[^?/]+))?]=]

return {
  name = "soundcloud:set",
  key = "SoundcloudSet",
  hosts = { "soundcloud.com", "www.soundcloud.com", "m.soundcloud.com" },
  urls = { VALID },
  netrc_machine = "soundcloud",
  login = login,
  initialize = initialize,
  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local full_title = m.uploader .. "/sets/" .. m.slug_title
    local token = nn(m.token)
    if token == "" then token = nil end
    if token then full_title = full_title .. "/" .. token end
    local info = call_api_or_fail(API_V2_BASE .. "resolve?url=" .. BASE_URL .. full_title, full_title)
    if not tbl(info) then mmrl.fail("Unable to read the set JSON", full_title, { expected = false }) end
    if info.errors ~= nil then
      local msgs = {}
      for _, err in ipairs(tbl(info.errors) or {}) do
        msgs[#msgs + 1] = mmrl.str_or_none(tbl(err) and err.error_message) or "None"
      end
      mmrl.fail("unable to download video webpage: " .. table.concat(msgs, ","), nil, { expected = false })
    end
    return extract_set(info, token)
  end,
}
