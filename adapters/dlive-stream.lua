-- DLive live streams (dlive.tv/<name>): the channel's live HLS stream, from DLive's GraphQL API, as yt-dlp's
-- DLiveStreamIE reads it.

local VALID = { [[https?://(?:www\.)?dlive\.tv/(?!p/)(?P<id>[\w.-]+)]] }

local function is_dict(x) return type(x) == "table" and x ~= mmrl.null and (next(x) == nil or #x == 0) end

local function nonnull(v) if v == mmrl.null then return nil end return v end

-- Python's obj[k] on JSON: a KeyError becomes yt-dlp's extractor error for `id`, or with no id the bare KeyError.
local function key(obj, k, id)
  if not is_dict(obj) or obj[k] == nil then
    if id == nil then mmrl.fail("'" .. k .. "'", nil, { bare = true }) end
    mmrl.fail(id .. ": An extractor error has occurred. (caused by KeyError('" .. k .. "'))", nil,
      { expected = false, bare = true })
  end
  return obj[k]
end

local function get(obj, k) if not is_dict(obj) then return nil end return nonnull(obj[k]) end

local function str(v) if type(v) == "string" then return v end return nil end

-- _download_json: the API's JSON, fatal.
local function download_json(url, id, opts)
  mmrl.report(id .. ": Downloading JSON metadata")
  local o = { require_ok = true, note = "Unable to download JSON metadata", video_id = id }
  for k, v in pairs(opts or {}) do o[k] = v end
  local body = mmrl.fetch(url, o).body
  return mmrl.parse_json(body, id)
end


local function py_str(v)
  if v == mmrl.null then return "None" end
  if v == true then return "True" end
  if v == false then return "False" end
  if math.type(v) == "integer" then return tostring(v) end
  if type(v) == "number" then return mmrl.str_or_none(v) end
  if type(v) == "table" then return nil end
  return tostring(v)
end

local function is_list(x) return type(x) == "table" and x ~= mmrl.null and (next(x) == nil or #x > 0) end

-- _extract_m3u8_formats_and_subtitles: the HLS playlist's formats and subtitles. `fatal` false keeps going without them.
local function m3u8(url, id, opts)
  opts = opts or {}
  mmrl.report(id .. ": Downloading m3u8 information")
  local r = mmrl.fetch(url, { require_ok = true, fatal = opts.fatal, note = "Failed to download m3u8 information", video_id = id })
  if not r then return {}, nil end
  local media, subs = mmrl.m3u8_formats(r.body, r.url, { ext = "mp4", id = opts.id })
  return media or {}, subs
end

-- Python's `a or b` on JSON values.
local function truthy(v)
  if v == nil or v == mmrl.null or v == false or v == 0 or v == "" then return false end
  if type(v) == "table" and next(v) == nil then return false end
  return true
end


-- json.dumps({'query': q}): the GraphQL request as Python writes it, with ", " and ": ".
local function graphql_body(query) return '{"query": ' .. mmrl.json_encode(query) .. '}' end
return {
  name = "dlive:stream",
  key = "DLiveStream",
  hosts = { "dlive.tv", "www.dlive.tv" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local display_name = m.id
    local query = 'query {\n  userByDisplayName(displayname:"' .. display_name .. '") {\n    livestream {\n      content\n'
      .. '      createdAt\n      title\n      thumbnailUrl\n      watchingCount\n    }\n    username\n  }\n}'
    local user = key(key(download_json("https://graphigo.prd.dlive.tv/", display_name, {
      method = "POST", body = graphql_body(query),
      headers = { ["Content-Type"] = "application/x-www-form-urlencoded" } }), "data", display_name), "userByDisplayName", display_name)
    local live = key(user, "livestream", display_name)
    -- Offline, DLive gives no livestream, and yt-dlp's livestream['title'] fails on None.
    if live == mmrl.null then mmrl.fail("'NoneType' object is not subscriptable", nil, { bare = true }) end
    local title = key(live, "title", display_name)
    local username = key(user, "username", display_name)
    local media = m3u8("https://live.prd.dlive.tv/hls/live/" .. py_str(username) .. ".m3u8", display_name)
    return {
      id = display_name,
      title = title,
      uploader = display_name,
      uploader_id = username,
      media = media,
      description = get(live, "content"),
      thumbnail = get(live, "thumbnailUrl"),
      is_live = true,
      timestamp = nonnull(mmrl.int_or_none(get(live, "createdAt"), 1000)),
      view_count = nonnull(mmrl.int_or_none(get(live, "watchingCount"))),
    }
  end,
}
