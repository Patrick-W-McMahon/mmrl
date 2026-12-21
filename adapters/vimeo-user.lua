-- A Vimeo member's videos (vimeo.com/<name> and vimeo.com/<name>/videos), as yt-dlp's
-- VimeoUserIE lists them.

local LOGIN_REQUIRED = false
-- yt-dlp's pattern, less the player links that its VimeoIE, tried first, takes.
local VALID = [[https://vimeo\.com/(?!(?:[0-9]+|watchlater)(?:$|[?#/])|(?:play_redirect_hls|moogaloop\.swf)\?clip_id=[0-9])(?P<id>[^/]+)(?:/videos)?/?(?:$|[?#])]]
local TITLE_RE = [[<a[^>]+?class="user">([^<>]+?)</a>]]
local LIST_TITLE = nil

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

-- The address of one page of the list.
local function page_url(base_url, pagenum)
  return base_url .. "/videos/page:" .. pagenum .. "/"
end

-- yt-dlp's VimeoChannelIE._title_and_entries: the list's pages, read one at a time, with
-- the title from the first.
local MORE_PAGES_RE = [[<a.+?rel="next"]]
local CLIPS_RE = [[id="clip_(\d+)"[^>]*>\s*<a[^>]+href="(/(?:[^/]+/)*\1)(?:[^>]+\btitle="([^"]+)")?]]

local function list_page(list_id, base_url, pagenum)
  local url, headers = page_url(base_url, pagenum)
  mmrl.report((list_id and (list_id .. ": ") or "") .. "Downloading page " .. pagenum)
  local r = mmrl.fetch(url, { headers = headers, require_ok = true, note = "Unable to download webpage", video_id = list_id })
  local webpage = r.body
  local result = { type = "playlist", entries = {} }
  if pagenum == 1 then
    result.id = list_id
    result.title = LIST_TITLE or mmrl.html_search_regex(TITLE_RE, webpage, "list title", { fatal = false })
  end
  local entries = result.entries
  local clips = mmrl.re_findall(CLIPS_RE, webpage)
  if #clips > 0 then
    for _, clip in ipairs(clips) do
      entries[#entries + 1] = {
        type = "url", url = mmrl.urllib.urljoin(base_url, clip[2]), ie = "vimeo", id = clip[1], title = clip[3],
      }
    end
  else
    -- A looser look for the videos' ids.
    for _, video_id in ipairs(mmrl.re_findall([=[id=["']clip_(\d+)]=], webpage)) do
      entries[#entries + 1] = { type = "url", url = "https://vimeo.com/" .. video_id, ie = "vimeo", id = video_id }
    end
  end
  if mmrl.re_search(MORE_PAGES_RE, webpage, "s") then
    result.next_page = mmrl.json_encode({ list_id or mmrl.null, base_url, pagenum + 1 })
  elseif pagenum == 1 then
    -- yt-dlp reads these pages from a generator, whose length it learns only by reading past its end, so
    -- even a list of one page ends with a page of nothing.
    result.next_page = mmrl.json_encode({ list_id or mmrl.null, base_url, mmrl.null })
  end
  return result
end

local function next_page(token)
  local t = mmrl.json_decode(token)
  if nn(t[3]) == nil then return { type = "playlist", entries = {} } end
  return list_page(nn(t[1]), t[2], t[3])
end

local function extract(url)
  local list_id = id_of(url)
  return list_page(list_id, "https://vimeo.com/" .. list_id, 1)
end

return {
  name = "vimeo:user",
  key = "VimeoUser",
  hosts = { "vimeo.com" },
  urls = { VALID },
  netrc_machine = "vimeo",
  login = login,
  initialize = initialize,
  extract = extract,
  page = next_page,
}
