-- Dailymotion channels (dailymotion.com/<channel>, dailymotion.com/user/<channel>), as yt-dlp's
-- DailymotionUserIE reads their videos from Dailymotion's GraphQL API, 100 a page.
--
-- yt-dlp tries its video extractor first, which takes the player pages
-- (dailymotion.com/player.html?video=...). MMRL tries adapters in file name order, which puts
-- this one first, so its pattern leaves those pages out.

local NAME = "dailymotion:user"
local OBJECT_TYPE = "channel"
local VALID = [=[https?://(?:www\.)?dailymotion\.[a-z]{2,3}/(?!(?:embed|swf|#|video|playlist|search|crawler)/)(?!player(?:/[\da-z]+)?\.html\?(?:video|playlist)=)(?:(?:old/)?user/)?(?P<id>[^/?#]+)]=]

-- Dailymotion has a site in many countries; these are the ones mmrl knows.
local TLDS = { "com", "fr", "de", "es", "it", "pl", "nl", "be", "ch", "at", "pt", "br", "mx", "ar", "in", "jp",
  "kr", "ru", "tr", "ca", "us", "co", "ro", "gr" }
local HOSTS = {}
for _, tld in ipairs(TLDS) do
  HOSTS[#HOSTS + 1] = "dailymotion." .. tld
  HOSTS[#HOSTS + 1] = "www.dailymotion." .. tld
end

local function tbl(v)
  if type(v) == "table" and v ~= mmrl.null then return v end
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

-- yt-dlp's DailymotionPlaylistBaseIE._fetch_page: one page of the list's videos, page 1 first.
local PAGE_SIZE = 100

local function fetch_page(list_id, page)
  local fields = "videos(allowExplicit: " .. (family_filter and "false" or "true") .. ", first: " .. PAGE_SIZE ..
    ", page: " .. page .. ") {\n      edges {\n        node {\n          xid\n          url\n        }\n      }\n    }"
  local videos = call_api(OBJECT_TYPE, list_id, fields, "Downloading page " .. page).videos
  local entries = {}
  for _, edge in ipairs((tbl(videos) or {}).edges or {}) do
    local node = edge.node
    entries[#entries + 1] = { type = "url", url = node.url, ie = "dailymotion", id = node.xid }
  end
  return entries
end

-- yt-dlp's OnDemandPagedList: a page with fewer than PAGE_SIZE videos is the last.
local function playlist_page(list_id, page, first)
  local entries = fetch_page(list_id, page)
  local result = { type = "playlist", entries = entries }
  if first then result.id = list_id end
  if #entries >= PAGE_SIZE then result.next_page = list_id .. " " .. (page + 1) end
  return result
end

local function next_page(token)
  local list_id, page = token:match("^(.*) (%d+)$")
  return playlist_page(list_id, tonumber(page), false)
end

return {
  name = NAME,
  key = "DailymotionUser",
  hosts = HOSTS,
  urls = { VALID },
  netrc_machine = "dailymotion",
  -- yt-dlp signs in when it asks for the access token, not before.
  login = function() end,
  initialize = initialize,
  extract = function(url)
    return playlist_page(mmrl.re_match(VALID, url).id, 1, true)
  end,
  page = next_page,
}
