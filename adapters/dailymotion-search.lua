-- Dailymotion searches (dailymotion.com/search/<terms>/videos), as yt-dlp's DailymotionSearchIE
-- reads them from Dailymotion's GraphQL API, 20 videos a page.

local NAME = "dailymotion:search"
local VALID = [=[https?://(?:www\.)?dailymotion\.[a-z]{2,3}/search/(?P<id>[^/?#]+)/videos]=]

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

local PAGE_SIZE = 20
local SEARCH_QUERY = "query SEARCH_QUERY( $query: String! $page: Int $limit: Int ) { search { videos( query: $query first: $limit page: $page ) { edges { node { xid } } } } } "

-- yt-dlp's _call_search_api and _fetch_page.
local function fetch_page(term, page)
  if not authorization then authorization = "Bearer " .. get_token(term) end
  mmrl.report('Searching "' .. term .. '" page ' .. page)
  local variables = mmrl.ordered()
  variables.limit = 20
  variables.page = page
  variables.query = term
  local request = mmrl.ordered()
  request.operationName = "SEARCH_QUERY"
  request.query = SEARCH_QUERY
  request.variables = variables
  local r = mmrl.fetch(GRAPHQL, {
    method = "POST", body = mmrl.json_encode(request),
    headers = { ["Content-Type"] = "application/json", Origin = "https://www.dailymotion.com", Authorization = authorization },
    require_ok = true, note = "Unable to download JSON metadata",
  })
  local resp = mmrl.json_decode(r.body)
  local obj = tbl((tbl(resp.data) or {}).search)
  if not obj or next(obj) == nil then
    local err = (tbl((tbl(resp.errors) or {})[1]) or {}).message
    mmrl.fail(type(err) == "string" and err or "Could not fetch search data", nil, { expected = false })
  end
  local entries = {}
  for _, edge in ipairs((tbl(tbl(obj.videos) or {}) or {}).edges or {}) do
    local xid = (tbl(tbl(edge) and edge.node) or {}).xid
    if xid ~= nil and xid ~= mmrl.null then
      entries[#entries + 1] = { type = "url", url = "https://www.dailymotion.com/video/" .. tostring(xid), ie = "dailymotion", id = xid }
    end
  end
  return entries
end

-- yt-dlp's OnDemandPagedList: a page with fewer than PAGE_SIZE videos is the last.
local function search_page(term, page, first)
  local entries = fetch_page(term, page)
  local result = { type = "playlist", entries = entries }
  if first then
    result.id = term
    result.title = term
  end
  if #entries >= PAGE_SIZE then result.next_page = (page + 1) .. " " .. term end
  return result
end

return {
  name = NAME,
  key = "DailymotionSearch",
  hosts = HOSTS,
  urls = { VALID },
  netrc_machine = "dailymotion",
  -- yt-dlp signs in when it asks for the access token, not before.
  login = function() end,
  initialize = initialize,
  extract = function(url)
    return search_page(mmrl.urllib.unquote_plus(mmrl.re_match(VALID, url).id), 1, true)
  end,
  page = function(token)
    local page, term = token:match("^(%d+) (.*)$")
    return search_page(term, tonumber(page), false)
  end,
}
