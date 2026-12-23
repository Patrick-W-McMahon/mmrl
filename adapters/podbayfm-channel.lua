-- Podbay shows (podbay.fm/p/<show>): every episode, ten to a page from Podbay's API, as yt-dlp's PodbayFMChannelIE
-- reads them.

local VALID = [[https?://podbay\.fm/p/(?P<id>[^/?#]+)/?(?:$|[?#])]]
local PAGE_SIZE = 10

-- Python's obj[k] on JSON: a KeyError becomes yt-dlp's extractor error.
local function key(obj, k, id)
  if type(obj) ~= "table" or obj == mmrl.null or obj[k] == nil then
    mmrl.fail(id .. ": An extractor error has occurred. (caused by KeyError(" .. "'" .. k .. "'" .. "))", nil,
      { expected = false, bare = true })
  end
  return obj[k]
end

local function is_str(v) return type(v) == "string" end

-- traverse_obj's {func}: the function's value, or nothing where it raises.
local function try(f, v)
  local ok, r = pcall(f, v)
  if ok and r ~= mmrl.null then return r end
  return nil
end

-- result_from_props: what an episode's props say, as yt-dlp's podbayfm.py reads them.
local function result_from_props(props)
  local r = { ext = "mp3", vcodec = "none" }
  if type(props) ~= "table" or props == mmrl.null or #props > 0 then props = {} end
  if is_str(props._id) then r.id = props._id end
  if is_str(props.title) then r.title = props.title end
  r.url = try(mmrl.url_or_none, props.mediaURL)
  r.description = try(mmrl.clean_html, props.description)
  local image = try(mmrl.jwt_decode_hs256, props.image)
  if type(image) == "table" and #image == 0 then r.thumbnail = try(mmrl.url_or_none, image.url) end
  r.timestamp = try(mmrl.int_or_none, props.timestamp)
  r.duration = try(mmrl.int_or_none, props.duration)
  return r
end

local function as_result(r)
  local media_url = r.url
  r.url, r.ext, r.vcodec = nil, nil, nil
  r.single_format = true
  r.media = { { url = media_url, ext = "mp3", vcodec = "none", kind = "audio" } }
  return r
end

-- yt-dlp passes the note where the id goes, so the page's note names the show and its id names the page.
local function fetch_page(channel_id, pagenum)
  local label = "Downloading channel JSON page " .. (pagenum + 1)
  mmrl.report(label .. ": " .. channel_id)
  local body = mmrl.fetch(string.format("https://podbay.fm/api/podcast?reverse=true&page=%d&slug=%s", pagenum,
    channel_id), { require_ok = true, note = "Unable to download JSON metadata", video_id = label }).body
  local data = mmrl.parse_json(body, label)
  return key(data, "podcast", channel_id)
end

local function results_from_page(channel_id, page)
  local entries = {}
  for _, e in ipairs(key(page, "episodes", channel_id)) do
    local r = as_result(result_from_props(e))
    r.ie = "PodbayFM"
    r.webpage_url = "https://podbay.fm/p/" .. channel_id .. "/e/" .. tostring(key(e, "timestamp", channel_id))
    entries[#entries + 1] = r
  end
  return entries
end

-- OnDemandPagedList: a page with fewer than PAGE_SIZE episodes is the last.
local function playlist_page(channel_id, pagenum, page)
  local entries = results_from_page(channel_id, page)
  local result = { type = "playlist", entries = entries }
  if #entries >= PAGE_SIZE then result.next_page = (pagenum + 1) .. "/" .. channel_id end
  return result
end

return {
  name = "PodbayFMChannel",
  hosts = { "podbay.fm" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local channel_id = m.id
    local first_page = fetch_page(channel_id, 0)
    local result = playlist_page(channel_id, 0, first_page)
    result.id = channel_id
    local title = type(first_page) == "table" and first_page ~= mmrl.null and first_page.title or nil
    if title ~= mmrl.null then result.title = title end
    return result
  end,

  page = function(token)
    local pagenum, channel_id = token:match("^(%d+)/(.+)$")
    pagenum = tonumber(pagenum)
    return playlist_page(channel_id, pagenum, fetch_page(channel_id, pagenum))
  end,
}
