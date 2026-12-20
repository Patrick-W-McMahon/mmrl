-- Albums, sets and recommended tracks for a SoundCloud track
-- (soundcloud.com/<user>/<track>/albums, sets or recommended), as yt-dlp's SoundcloudRelatedIE.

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


-- SoundcloudPagedPlaylistBaseIE: a list the API gives 200 at a time, followed through each
-- page's next_href. yt-dlp asks for these pages with a browser's TLS (SoundCloud's bot
-- check refuses others); mmrl only shows yt-dlp's warning for that and asks as usual.
-- Python's "{}".format(v): None for a missing value.
local function pyformat(v)
  if v == nil or v == mmrl.null then return "None" end
  return mmrl.str_or_none(v) or "None"
end

local function resolve_entry(e)
  if not tbl(e) then return nil end
  for _, cand in ipairs({ e, tbl(e.track) or false, tbl(e.playlist) or false }) do
    if cand then
      local permalink_url = mmrl.url_or_none(nn(cand.permalink_url))
      if permalink_url then
        local entry = { type = "url", url = permalink_url, ie = false }
        if mmrl.adapter_for(permalink_url) == "soundcloud" then entry.ie = "soundcloud" end
        entry.id = mmrl.str_or_none(nn(cand.id))
        entry.title = str(cand.title)
        return entry
      end
    end
  end
  return nil
end

local function track_page(url, playlist_id, n)
  local query = { { "limit", "200" }, { "linked_partitioning", "1" } }
  if n == 1 then query[#query + 1] = { "offset", "0" } end
  local retries = mmrl.extractor_retries()
  local attempt = 1
  local response
  while true do
    local data, r = call_api(url, playlist_id, "Downloading track page " .. n, query, true)
    if not r then
      response = data
      break
    end
    -- The API now and then answers 502; yt-dlp tries the page again.
    if r.status ~= 502 or attempt > retries then api_error(r, playlist_id) end
    mmrl.report_retry("HTTP Error 502: Bad Gateway", attempt, retries)
    attempt = attempt + 1
  end
  local entries = {}
  for _, e in ipairs(tbl(tbl(response) and response.collection) or {}) do
    -- An entry with no link stays in its place, empty, as yt-dlp's None.
    entries[#entries + 1] = resolve_entry(e) or mmrl.null
  end
  local result = { type = "playlist", entries = entries }
  local next_url = tbl(response) and nn(response.next_href)
  if truthy(next_url) then
    result.next_page = mmrl.json_encode({ url = next_url, id = playlist_id or mmrl.null, n = n + 1 })
  end
  return result
end

local function next_track_page(token)
  local t = mmrl.json_decode(token)
  return track_page(t.url, nn(t.id), t.n)
end

-- _extract_playlist: the list with its id and title, and no entries yet. yt-dlp reads the
-- pages only as it goes through the entries, after it has said which playlist it downloads,
-- so the first page comes through page() too, and an error there leaves the playlist as it is.
local function paged_playlist(url, playlist_id, title)
  return {
    type = "playlist", id = playlist_id, title = title, entries = {},
    next_page = mmrl.json_encode({ url = url, id = playlist_id or mmrl.null, n = 1 }),
  }
end

local VALID = [=[https?://(?:(?:www|m)\.)?soundcloud\.com/(?P<slug>[\w\d-]+/[\w\d-]+)/(?P<relation>albums|sets|recommended)]=]

local BASE_URL_MAP = {
  albums = "tracks/%s/albums",
  sets = "tracks/%s/playlists_without_albums",
  recommended = "tracks/%s/related",
}

return {
  name = "soundcloud:related",
  key = "SoundcloudRelated",
  hosts = { "soundcloud.com", "www.soundcloud.com", "m.soundcloud.com" },
  urls = { VALID },
  netrc_machine = "soundcloud",
  login = login,
  initialize = initialize,
  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local slug, relation = m.slug, m.relation
    local track = call_api_or_fail(API_V2_BASE .. "resolve?url=" .. BASE_URL .. slug, slug, "Downloading track info")
    if not tbl(track) then mmrl.fail("Unable to read the track info", slug, { expected = false }) end
    if truthy(track.errors) then
      local msgs = {}
      for _, err in ipairs(tbl(track.errors) or {}) do
        local text = tbl(err) and err.error_message
        msgs[#msgs + 1] = text == mmrl.null and "None" or tostring(text)
      end
      mmrl.fail("soundcloud:related said: " .. table.concat(msgs, ","))
    end
    local track_id = mmrl.str_or_none(nn(track.id))
    if not track_id then mmrl.fail("Unable to read the track info", slug, { expected = false }) end
    local name = truthy(track.title) and pyformat(track.title) or slug
    return paged_playlist(API_V2_BASE .. BASE_URL_MAP[relation]:format(track_id), track_id, name .. " (" .. relation:sub(1, 1):upper() .. relation:sub(2) .. ")")
  end,
  page = next_track_page,
}
