-- Odysee and LBRY playlists (odysee.com/$/playlist/<id> and $/list/<id>), as yt-dlp's LBRYPlaylistIE
-- reads the collection's claims and lists them with claim_search, 50 a page.

local NAME = "lbry:playlist"
local BASE = [=[(?:https?://(?:www\.)?(?:lbry\.tv|odysee\.com)/|lbry://)]=]
local CLAIM_ID = [=[[0-9a-f]{1,40}]=]
local OPT_CLAIM_ID = [=[[^$@:/?#&]+(?:[:#]]=] .. CLAIM_ID .. ")?"
local HOSTS = { "lbry.tv", "www.lbry.tv", "odysee.com", "www.odysee.com" }
local SUPPORTED = { video = true, audio = true }
local PAGE_SIZE = 50

local function is_table(v) return type(v) == "table" and v ~= mmrl.null end
local function str(v) if type(v) == "string" then return v end end
local function get(t, ...)
  for _, k in ipairs({ ... }) do
    if not is_table(t) then return nil end
    t = t[k]
  end
  if t == mmrl.null then return nil end
  return t
end

-- Python's truth: nil, false, "", 0 and empty tables are false.
local function truthy(v)
  if v == nil or v == false or v == mmrl.null or v == "" or v == 0 then return false end
  if type(v) == "table" then return next(v) ~= nil end
  return true
end

-- Python's f"{v}" for a value from JSON.
local function pystr(v)
  if v == nil or v == mmrl.null then return "None" end
  return mmrl.str_or_none(v)
end

-- A table that json_encode writes in the order its keys are set, from a list of pairs.
local function obj(pairs_list)
  local t = mmrl.ordered()
  for _, p in ipairs(pairs_list) do
    if p[2] ~= nil then t[p[1]] = p[2] end
  end
  return t
end

-- yt-dlp's LBRYBaseIE._call_api_proxy: one JSON-RPC call to the API proxy, with the sign-in token
-- from Odysee's auth_token cookie when there is one.
local function call_api(method, display_id, params, resource, error_id)
  local headers = { ["Content-Type"] = "application/json-rpc" }
  local token = mmrl.get_cookies("https://odysee.com")["auth_token"]
  if token then headers["x-lbry-auth-token"] = token end
  mmrl.report(display_id .. ": Downloading " .. resource .. " JSON metadata")
  local r = mmrl.fetch("https://api.lbry.tv/api/v1/proxy", {
    method = "POST", body = mmrl.json_encode(obj({ { "method", method }, { "params", params } })), headers = headers,
    require_ok = true, note = "Unable to download JSON metadata", video_id = display_id,
  })
  local response = mmrl.json_decode(r.body)
  local err = get(response, "error")
  if truthy(err) then
    mmrl.fail(NAME .. " said: " .. pystr(get(err, "code")) .. " - " .. pystr(get(err, "message")), error_id)
  end
  return get(response, "result")
end

-- _permanent_url: the claim's own address on the site the link came from.
local function permanent_url(url, claim_name, claim_id)
  local base = url:gsub("^lbry://", "https://lbry.tv/")
  return mmrl.urljoin(base, "/" .. claim_name .. ":" .. claim_id)
end

-- _parse_stream: the fields a claim gives.
local function parse_stream(stream, url)
  local value = get(stream, "value")
  local stream_type = str(get(value, "stream_type"))
  local tags
  if is_table(get(value, "tags")) then
    tags = {}
    for _, t in ipairs(get(value, "tags")) do
      if truthy(t) then tags[#tags + 1] = t end
    end
  end
  local info = {
    title = str(get(value, "title")),
    thumbnail = mmrl.url_or_none(get(value, "thumbnail", "url")),
    description = str(get(value, "description")),
    license = str(get(value, "license")),
    timestamp = mmrl.int_or_none(get(stream, "timestamp")),
    release_timestamp = mmrl.int_or_none(get(value, "release_time")),
    tags = tags,
    duration = stream_type and mmrl.int_or_none(get(value, stream_type, "duration")) or nil,
    channel = str(get(stream, "signing_channel", "value", "title")),
    channel_id = str(get(stream, "signing_channel", "claim_id")),
    uploader_id = str(get(stream, "signing_channel", "name")),
  }
  if truthy(info.uploader_id) and truthy(info.channel_id) then
    info.channel_url = permanent_url(url, info.uploader_id, info.channel_id)
  end
  return info
end

-- _fetch_page: one page of claim_search results, as "url" entries for the lbry adapter.
local function fetch_page(display_id, url, params, page)
  local page_params = obj({ { "no_totals", true }, { "page", page }, { "page_size", PAGE_SIZE } })
  for _, p in ipairs(params) do page_params[p[1]] = p[2] end
  local result = call_api("claim_search", display_id, page_params, "page " .. page, display_id)
  local entries = {}
  local items = get(result, "items")
  for _, item in ipairs(is_table(items) and items or {}) do
    if is_table(item) and truthy(item.name) and truthy(item.claim_id) then
      local e = parse_stream(item, url)
      e.type = "url"
      e.id = item.claim_id
      e.url = permanent_url(url, item.name, item.claim_id)
      e.ie = "lbry"
      entries[#entries + 1] = e
    end
  end
  return entries
end

-- _playlist_entries' search parameters, from the link's query, in yt-dlp's order.
local ORDER_BY = { new = { "release_time" }, top = { "effective_amount" }, trending = { "trending_group", "trending_mixed" } }
local DURATION = { long = ">=1200", short = "<=240" }

local function search_params(url, claim_param, error_id)
  local qs = mmrl.parse_qs(url)
  local function first(name, default)
    local v = qs[name]
    if v and v[1] then return v[1] end
    return default
  end
  local content = first("content")
  local order = ORDER_BY[first("order", "new")]
  if not order then mmrl.fail("Unsupported order: " .. first("order"), error_id, { expected = false }) end
  local params = {
    { "fee_amount", first("fee_amount", ">=0") },
    { "order_by", order },
    { "claim_type", "stream" },
    { "stream_types", (content == "audio" or content == "video") and { content } or { "video", "audio" } },
  }
  for _, p in ipairs(claim_param) do params[#params + 1] = p end
  local duration = first("duration")
  if truthy(duration) then
    if not DURATION[duration] then mmrl.fail("Unsupported duration: " .. duration, error_id, { expected = false }) end
    params[#params + 1] = { "duration", DURATION[duration] }
  end
  local language = first("language", "all")
  if language ~= "all" then
    local languages = { language }
    if language == "en" then languages[2] = "none" end
    params[#params + 1] = { "any_languages", languages }
  end
  return params
end

-- yt-dlp's OnDemandPagedList: a page with fewer than PAGE_SIZE entries is the last. The token
-- carries what the next page needs: its number, the list's id and the link.
local function playlist_page(display_id, url, params, page, metadata)
  local entries = fetch_page(display_id, url, params, page)
  local result = { type = "playlist", entries = entries }
  if metadata then
    result.id = display_id
    result.title = str(get(metadata, "value", "title"))
    result.description = str(get(metadata, "value", "description"))
  end
  if #entries >= PAGE_SIZE then
    result.next_page = mmrl.json_encode(obj({ { "n", page + 1 }, { "id", display_id }, { "url", url } }))
  end
  return result
end

local VALID = BASE .. [[\$/(?:play)?list/(?P<id>[0-9a-f-]+)]]

-- The playlist's claims, kept for its later pages.
local claims_of = {}

local function collection(display_id)
  local result = call_api("claim_search", display_id, obj({
    { "claim_ids", { display_id } }, { "no_totals", true }, { "page", 1 }, { "page_size", PAGE_SIZE },
  }), "playlist", display_id)
  local items = get(result, "items")
  local first = is_table(items) and items[1] or nil
  -- An empty list stays a JSON list: [] and not {}.
  local claims = mmrl.json_decode("[]")
  local listed = get(first, "value", "claims")
  if is_table(listed) then
    for _, c in ipairs(listed) do
      if type(c) == "string" then claims[#claims + 1] = c end
    end
  end
  claims_of[display_id] = claims
  return first, claims
end

local function extract(url)
  local display_id = mmrl.re_match(VALID, url).id
  local metadata, claims = collection(display_id)
  local params = search_params(url, { { "claim_ids", claims } }, display_id)
  return playlist_page(display_id, url, params, 1, metadata or {})
end

local function next_page(token)
  local t = mmrl.json_decode(token)
  local claims = claims_of[t.id]
  if not claims then
    local _
    _, claims = collection(t.id)
  end
  local params = search_params(t.url, { { "claim_ids", claims } }, t.id)
  return playlist_page(t.id, t.url, params, t.n, nil)
end

return {
  name = NAME,
  key = "LBRYPlaylist",
  hosts = HOSTS,
  urls = { VALID },
  extract = extract,
  page = next_page,
}
