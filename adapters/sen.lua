-- SEN videos (sen.com/video/<uuid>): the HLS stream and the details SEN's API gives, as yt-dlp's SenIE reads them.

local VALID = { [[https?://(?:www\.)?sen\.com/video/(?P<id>[0-9a-f-]+)]] }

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
local function download_json(url, id)
  mmrl.report(id .. ": Downloading JSON metadata")
  local body = mmrl.fetch(url, { require_ok = true, note = "Unable to download JSON metadata", video_id = id }).body
  return mmrl.parse_json(body, id)
end

-- _extract_m3u8_formats(url, id, 'mp4'): the HLS playlist's formats; a playlist that does not download ends it.
local function m3u8_formats(url, id)
  mmrl.report(id .. ": Downloading m3u8 information")
  local r = mmrl.fetch(url, { require_ok = true, note = "Failed to download m3u8 information", video_id = id })
  local media = mmrl.m3u8_formats(r.body, r.url, { ext = "mp4" })
  return media or {}
end

-- The first node of the API's data whose id is `id`, as traverse_obj's filter and `any` find it.
local function node(api, id)
  local nodes = get(get(api, "data"), "nodes")
  if type(nodes) ~= "table" or nodes == mmrl.null or is_dict(nodes) and next(nodes) ~= nil then return nil end
  for _, n in ipairs(nodes) do
    if is_dict(n) and n.id == id then return n end
  end
  return nil
end

return {
  name = "Sen",
  hosts = { "sen.com", "www.sen.com" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    local api = download_json("https://api.sen.com/content/public/video/" .. video_id, video_id)
    local m3u8_url
    local nodes = get(get(api, "data"), "nodes")
    if type(nodes) == "table" and not (is_dict(nodes) and next(nodes) ~= nil) then
      for _, n in ipairs(nodes) do
        if is_dict(n) and n.id == "player" then
          local u = str(get(get(n, "video"), "url"))
          u = u and nonnull(mmrl.url_or_none(u))
          if u then m3u8_url = u break end
        end
      end
    end
    m3u8_url = m3u8_url or ("https://vod.sen.com/videos/" .. video_id .. "/manifest.m3u8")

    local info = { id = video_id, media = m3u8_formats(m3u8_url, video_id) }
    local content = get(node(api, "details"), "content")
    if is_dict(content) then
      info.title = str(get(get(content, "title"), "text"))
      local descriptions = get(content, "descriptions")
      if type(descriptions) == "table" and not is_dict(descriptions) then
        info.description = str(get(descriptions[1], "text"))
      end
      local badges = get(content, "badges")
      local tags = {}
      if type(badges) == "table" then
        local list = badges
        if is_dict(badges) then
          list = {}
          for _, k in ipairs(mmrl.keys(badges)) do list[#list + 1] = badges[k] end
        end
        for _, b in ipairs(list) do
          local t = str(get(b, "text"))
          if t then tags[#tags + 1] = t end
        end
        info.tags = tags
      end
    end
    return info
  end,
}
