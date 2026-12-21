-- Vimeo showcases and albums (vimeo.com/showcase/<id>, vimeo.com/album/<id>, and their
-- /embed pages), as yt-dlp's VimeoAlbumIE lists them from Vimeo's API, with the showcase's
-- password from --video-password.

local LOGIN_REQUIRED = false
local VALID = [[https://vimeo\.com/(?:album|showcase)/(?P<id>[^/?#]+)(?:$|[?#]|(?P<is_embed>/embed))]]

local function id_of(url)
  local m = mmrl.re_match(VALID, url)
  return m and m.id or nil
end

-- The part the Vimeo list adapters share, as yt-dlp's VimeoBaseInfoExtractor: signing in,
-- Vimeo's web token and the cached android token. Each adapter runs in its own Lua state,
-- so vimeo-album.lua, vimeo-channel.lua, vimeo-group.lua, vimeo-likes.lua, vimeo-user.lua
-- and vimeo-watchlater.lua carry this same block; keep the copies the same. vimeo.lua has
-- a larger one.

local LOGIN_URL = "https://vimeo.com/log_in"
local REFERER_HINT = "Cannot download embed-only video without embedding URL. Please call yt-dlp " ..
  "with the URL of the page that embeds this video."
local ANDROID_CACHE_KEY = "oauth-token-android"

local function tbl(v)
  if type(v) == "table" and v ~= mmrl.null then return v end
  return nil
end

local function str(v)
  if type(v) == "string" then return v end
  return nil
end

local function nn(v)
  if v == mmrl.null then return nil end
  return v
end

-- Python's truth value, for the values JSON gives.
local function truthy(v)
  if v == nil or v == mmrl.null or v == false or v == "" or v == 0 then return false end
  if type(v) == "table" then return next(v) ~= nil end
  return true
end

local viewer_info
local android_token

local function logged_in()
  return mmrl.get_cookies("https://vimeo.com")["vimeo"] ~= nil
end

local function jwt_expired(token)
  return mmrl.jwt_decode_hs256(token).exp - mmrl.time() < 120
end

local function fetch_viewer_info(display_id, temp_id)
  if viewer_info and not jwt_expired(viewer_info.jwt) then return viewer_info end
  mmrl.report((display_id and (display_id .. ": ") or "") .. "Downloading web token info")
  local r = mmrl.fetch("https://vimeo.com/_next/viewer", {
    headers = { Accept = "application/json" },
    require_ok = true, note = "Failed to download web token info", video_id = display_id or temp_id,
  })
  viewer_info = mmrl.json_decode(r.body)
  return viewer_info
end

local function form(pairs_list)
  return mmrl.urllib.urlencode(pairs_list)
end

local function login(username, password, url)
  if logged_in() then return end
  local temp_id = id_of(url)
  local viewer = fetch_viewer_info(nil, temp_id)
  mmrl.report("Logging in")
  local ok, r = pcall(mmrl.fetch, LOGIN_URL, {
    method = "POST",
    body = form({ { "action", "login" }, { "email", username }, { "password", password or "" },
      { "service", "vimeo" }, { "token", viewer.xsrft } }),
    headers = { ["Content-Type"] = "application/x-www-form-urlencoded", Referer = LOGIN_URL },
  })
  if not ok then mmrl.fail("Unable to log in", temp_id, { expected = false }) end
  if r.status < 200 or r.status >= 300 then
    if r.status == 404 or r.status == 405 or r.status == 418 then
      mmrl.fail("Unable to log in: bad username or password", temp_id)
    end
    mmrl.fail("Unable to log in", temp_id, { expected = false })
  end
  -- The token info fetched before signing in is not the account's.
  viewer_info = nil
end

local function initialize(url)
  if logged_in() then return end
  if LOGIN_REQUIRED then
    local hint = mmrl.login_hint("any")
    mmrl.fail("This video is only available for registered users" .. (hint ~= "" and (". " .. hint) or ""), id_of(url))
  end
  -- A client named by the user is not replaced with a cached token's.
  if nn(mmrl.configuration_arg("client", { mmrl.null }, { ie_key = "vimeo" })[1]) then return end
  if android_token == nil then
    local token = mmrl.cache_load("vimeo", ANDROID_CACHE_KEY)
    if truthy(token) then android_token = token end
  end
  if android_token then
    mmrl.debug("Found cached android token; using android as default API client")
  end
end

-- ---- End of the shared part ----

-- str() of a JSON value, as Python's format() writes it.
local function pystr(v)
  if v == nil or v == mmrl.null then return "None" end
  if v == true then return "True" end
  if v == false then return "False" end
  if math.type(v) == "float" then
    if v == math.floor(v) and v > -1e16 and v < 1e16 then return string.format("%.1f", v) end
    return string.format("%.17g", v)
  end
  return tostring(v)
end

local PAGE_SIZE = 100

-- yt-dlp's _get_embed_params.
local function embed_params(is_embed, referer)
  local host = ""
  if referer and is_embed then
    host = (mmrl.urllib.urlparse(referer).netloc or ""):gsub("^.*@", ""):gsub(":%d*$", ""):lower()
  end
  return { { "is_embed", is_embed and "true" or "false" }, { "referrer", host } }
end

local function with(list, ...)
  local out = {}
  for _, p in ipairs(list) do out[#out + 1] = p end
  for _, p in ipairs({ ... }) do out[#out + 1] = p end
  return out
end

-- traverse_obj's {int} then {str_or_none}: only a whole number (or a boolean, which Python counts as one)
-- passes the type filter.
local function int_text(v)
  if math.type(v) == "integer" then return tostring(v) end
  if v == true then return "True" end
  if v == false then return "False" end
  return nil
end

local function json_or_fail(body, id)
  local ok, v = pcall(mmrl.json_decode, body)
  if not ok then mmrl.fail("Failed to parse JSON", id, { expected = false }) end
  return v
end

-- yt-dlp's _get_album_data_and_hashed_pass.
local function album_data(album_id, is_embed, referer, temp_id)
  local viewer = fetch_viewer_info(album_id)
  mmrl.report(album_id .. ": Downloading JSON metadata")
  local r = mmrl.fetch(mmrl.update_url_query("https://api.vimeo.com/albums/" .. album_id,
    with(embed_params(is_embed, referer), { "fields", "description,name,privacy" })), {
    headers = { Authorization = "jwt " .. tostring(viewer.jwt), Accept = "application/json" },
  })
  if r.status < 200 or r.status >= 300 then
    if is_embed and not referer and r.status == 403 then mmrl.fail(REFERER_HINT, album_id) end
    mmrl.http_error(r, { note = "Unable to download JSON metadata", video_id = album_id })
  end
  local album = tbl(json_or_fail(r.body, album_id)) or {}
  local hashed_pass
  if (tbl(album.privacy) or {}).view == "password" then
    local password = mmrl.video_password()
    if not truthy(password) then
      mmrl.fail("This album is protected by a password, use the --video-password option", album_id)
    end
    mmrl.report(album_id .. ": Verifying the password")
    local a = mmrl.fetch("https://vimeo.com/showcase/" .. album_id .. "/auth", {
      method = "POST",
      body = form({ { "password", password }, { "token", viewer.xsrft } }),
      headers = { ["X-Requested-With"] = "XMLHttpRequest", ["Content-Type"] = "application/x-www-form-urlencoded" },
    })
    if a.status == 401 then mmrl.fail("Wrong password", album_id) end
    if a.status < 200 or a.status >= 300 then
      mmrl.http_error(a, { note = "Unable to download JSON metadata", video_id = album_id })
    end
    local data = tbl(json_or_fail(a.body, album_id))
    if not data or data.hashed_pass == nil then
      -- A KeyError in an extractor, as yt-dlp's extract() reports it.
      mmrl.fail(temp_id .. ": An extractor error has occurred. (caused by KeyError('hashed_pass'))", nil,
        { expected = false, bare = true })
    end
    hashed_pass = data.hashed_pass
  end
  return album, hashed_pass
end

-- yt-dlp's _fetch_page, read as its OnDemandPagedList reads it: a page with fewer than
-- PAGE_SIZE videos is the last, and Vimeo's 400 for a page past the end ends the list.
local function album_page(state)
  local api_page = state.page + 1
  local query = with(embed_params(state.is_embed, state.referer), { "fields", "link,uri" }, { "page", tostring(api_page) },
    { "per_page", tostring(PAGE_SIZE) })
  if truthy(state.hashed_pass) then query[#query + 1] = { "_hashed_pass", pystr(state.hashed_pass) } end
  local viewer = fetch_viewer_info(state.album_id)
  mmrl.report(state.album_id .. ": Downloading page " .. api_page)
  local r = mmrl.fetch(mmrl.update_url_query("https://api.vimeo.com/albums/" .. state.album_id .. "/videos", query), {
    headers = { Authorization = "jwt " .. tostring(viewer.jwt), Accept = "application/json" },
  })
  local result = { type = "playlist", entries = {} }
  if r.status == 400 then return result end
  if r.status < 200 or r.status >= 300 then
    mmrl.http_error(r, { note = "Unable to download JSON metadata", video_id = state.album_id })
  end
  local body = tbl(json_or_fail(r.body, state.album_id))
  -- yt-dlp's KeyError, raised outside the extractor, prints as the bare key.
  if not body or body.data == nil then mmrl.fail("'data'") end
  local entries = result.entries
  for _, video in ipairs(tbl(body.data) or {}) do
    video = tbl(video) or {}
    local link = nn(video.link)
    if truthy(link) then
      local uri = nn(video.uri)
      local video_id
      if truthy(uri) then
        video_id = nn(mmrl.search_regex([[/videos/(\d+)]], uri, "id", { default = mmrl.null }))
      end
      local skip = false
      if state.is_embed then
        if not video_id then
          mmrl.warn("Skipping due to missing video ID: " .. pystr(link))
          skip = true
        else
          link = "https://player.vimeo.com/video/" .. video_id
          if state.referer then link = mmrl.smuggle_url(link, { referer = state.referer }) end
        end
      end
      if not skip then entries[#entries + 1] = { type = "url", url = link, ie = "vimeo", id = video_id } end
    end
  end
  if #entries >= PAGE_SIZE then
    local nxt = {}
    for k, v in pairs(state) do nxt[k] = v end
    nxt.page = state.page + 1
    result.next_page = mmrl.json_encode(nxt)
  end
  return result
end

local function next_page(token)
  local t = mmrl.json_decode(token)
  return album_page({ album_id = t.album_id, hashed_pass = nn(t.hashed_pass), is_embed = t.is_embed,
    referer = nn(t.referer), page = t.page })
end

local function extract(page_url)
  local url, data = mmrl.unsmuggle_url(page_url, {})
  local m = mmrl.re_match(VALID, url)
  local album_id, is_embed = m.id, m.is_embed ~= nil
  local referer = str((tbl(data) or {}).referer)

  if not mmrl.re_fullmatch("[0-9]+", album_id) then
    mmrl.report(album_id .. ": Downloading album info")
    local r = mmrl.fetch("https://vimeo.com/showcase/" .. album_id .. "/auth", {
      headers = { ["X-Requested-With"] = "XMLHttpRequest" },
    })
    if (r.status < 200 or r.status >= 300) and r.status ~= 401 and r.status ~= 403 then
      mmrl.http_error(r, { note = "Unable to download JSON metadata", video_id = album_id })
    end
    local auth_info = json_or_fail(r.body, album_id)
    local numeric = int_text(nn((tbl((tbl(auth_info) or {}).metadata) or {}).id))
    if not numeric then mmrl.fail("Unable to extract album ID", album_id, { expected = false }) end
    album_id = numeric
  end

  local album, hashed_pass = album_data(album_id, is_embed, referer, m.id)
  local state = { album_id = album_id, hashed_pass = hashed_pass or mmrl.null, is_embed = is_embed,
    referer = referer or mmrl.null, page = 0 }
  return {
    type = "playlist", id = album_id, title = str(nn(album.name)), description = str(nn(album.description)),
    entries = {}, next_page = mmrl.json_encode(state),
  }
end

return {
  name = "vimeo:album",
  key = "VimeoAlbum",
  hosts = { "vimeo.com" },
  urls = { VALID },
  netrc_machine = "vimeo",
  login = login,
  initialize = initialize,
  extract = extract,
  page = next_page,
}
