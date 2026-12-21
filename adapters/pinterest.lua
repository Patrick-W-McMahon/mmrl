-- Pinterest pins (pinterest.com/pin/<id>) and boards (pinterest.com/<user>/<board>), as yt-dlp's
-- PinterestIE and PinterestCollectionIE read them: the pin or board from Pinterest's resource API,
-- its videos as MP4 files and HLS playlists, and a pin that embeds a video from another site as
-- that site's video under the pin's details.
--
-- This file makes the pin adapter. MMRL runs it again for the board adapter, which shares its API
-- call and the way it reads a pin.
local VARIANT = ...
local NAME = VARIANT or "Pinterest"

local TLDS = {
  "com", "fr", "de", "ch", "jp", "cl", "ca", "it", "co.uk", "nz", "ru", "com.au", "at", "pt", "co.kr", "es",
  "com.mx", "dk", "ph", "th", "com.uy", "co", "nl", "info", "kr", "ie", "vn", "com.vn", "ec", "mx", "in", "pe",
  "co.at", "hu", "co.in", "co.nz", "id", "com.ec", "com.py", "tw", "be", "uk", "com.bo", "com.pe",
}
local HOSTS = {}
local tld_pattern = {}
for _, tld in ipairs(TLDS) do
  HOSTS[#HOSTS + 1] = "pinterest." .. tld
  HOSTS[#HOSTS + 1] = "*.pinterest." .. tld
  tld_pattern[#tld_pattern + 1] = (tld:gsub("%.", "\\."))
end
local VALID_BASE = [[https?://(?:[^/]+\.)?pinterest\.(?:]] .. table.concat(tld_pattern, "|") .. ")"
local VALID_PIN = VALID_BASE .. [[/pin/(?:[\w-]+--)?(?P<id>\d+)]]
local VALID_COLLECTION = VALID_BASE .. [[/(?P<username>[^/]+)/(?P<id>[^/?#&]+)]]
local VALID = NAME == "Pinterest" and VALID_PIN or VALID_COLLECTION

local function nn(v)
  if v == mmrl.null then return nil end
  return v
end

local function tbl(v)
  if type(v) == "table" and v ~= mmrl.null then return v end
  return nil
end

local function str(v)
  if type(v) == "string" then return v end
  return nil
end

-- A JSON list (a table with no keys but 1..n), as traverse_obj's expected_type=list takes it.
local function list_of(v)
  if not tbl(v) then return nil end
  if mmrl.json_encode(v):sub(1, 1) ~= "[" then return nil end
  return v
end

local function obj(pairs_list)
  local t = mmrl.ordered()
  for _, p in ipairs(pairs_list) do t[p[1]] = p[2] end
  return t
end

-- The id yt-dlp's extract() names in an error raised without one: the URL's id as it is written.
local function temp_id(url)
  local m = url and mmrl.re_match(VALID, url)
  return m and nn(m.id) or nil
end

-- A KeyError in an extractor, as yt-dlp's extract() reports it.
local function key_error(key, error_id)
  mmrl.fail((error_id and error_id .. ": " or "") .. "An extractor error has occurred. (caused by KeyError('" .. key .. "'))",
    nil, { expected = false, bare = true })
end

-- Python's own error for an operation on a value of the wrong kind, as yt-dlp prints it bare.
local function type_error(text)
  mmrl.fail(text, nil, { expected = true, bare = true })
end

local function python_type(v)
  if v == nil or v == mmrl.null then return "NoneType" end
  if type(v) == "boolean" then return "bool" end
  if math.type(v) == "integer" then return "int" end
  if type(v) == "number" then return "float" end
  if type(v) == "string" then return "str" end
  if list_of(v) then return "list" end
  return "dict"
end

-- value[key] in Python: a KeyError for a dict without it, a TypeError for a value that is no dict.
local function index(value, key, error_id)
  if type(value) == "string" then type_error("string indices must be integers, not 'str'") end
  if list_of(value) then type_error("list indices must be integers or slices, not str") end
  if not tbl(value) then type_error("'" .. python_type(value) .. "' object is not subscriptable") end
  local v = value[key]
  if v == nil then key_error(key, error_id) end
  return v
end

-- _call_api: one resource from Pinterest's API, its 'resource_response'.
local function call_api(resource, video_id, options, error_id)
  local url = mmrl.update_url_query("https://www.pinterest.com/resource/" .. resource .. "Resource/get/", {
    { "data", mmrl.json_encode(obj({ { "options", options } })) },
  })
  mmrl.report(video_id .. ": Download " .. resource .. " JSON metadata")
  local r = mmrl.fetch(url, {
    headers = { ["X-Pinterest-PWS-Handler"] = "www/[username].js" },
    require_ok = true, note = "Unable to download JSON metadata", video_id = video_id,
  })
  return index(mmrl.json_decode(r.body), "resource_response", error_id)
end

-- traverse_obj over alternative keys: the first one that is there, an empty object counting as not.
local function first_of(data, keys)
  for _, k in ipairs(keys) do
    local v = nn(data[k])
    if v ~= nil and not (tbl(v) and not list_of(v) and next(v) == nil) then return v end
  end
  return nil
end

-- The list of a pin's video files: from 'videos', or from the first video of its story pages.
local function video_list(data)
  local function non_empty_dict(v)
    v = tbl(v)
    if v and not list_of(v) and next(v) ~= nil then return v end
    return nil
  end
  local videos = tbl(data.videos)
  local found = videos and non_empty_dict(videos.video_list)
  if found then return found end
  local story = tbl(data.story_pin_data)
  local pages = story and list_of(story.pages) or {}
  for _, page in ipairs(pages) do
    local blocks = tbl(page) and list_of(page.blocks) or {}
    for _, block in ipairs(blocks) do
      local video = tbl(block) and tbl(block.video)
      found = video and non_empty_dict(video.video_list)
      if found then return found end
    end
  end
  return {}
end

local function m3u8_formats(url, video_id, m3u8_id)
  mmrl.report(video_id .. ": Downloading m3u8 information")
  local r = mmrl.fetch(url, { fatal = false, note = "Failed to download m3u8 information", video_id = video_id })
  if not r then return {} end
  return mmrl.m3u8_formats(r.body, r.url, { id = m3u8_id, ext = "mp4" }) or {}
end

-- _extract_video: a pin as a video, or as the video it embeds from another site.
local function extract_video(data, error_id)
  local video_id = index(data, "id", error_id)
  local thumbnails = {}
  local images = tbl(data.images)
  if images and not list_of(images) then
    for _, k in ipairs(mmrl.keys(images)) do
      local thumbnail = tbl(images[k])
      local thumbnail_url = thumbnail and not list_of(thumbnail) and mmrl.url_or_none(nn(thumbnail.url))
      if thumbnail_url then
        thumbnails[#thumbnails + 1] = obj({
          { "url", thumbnail_url },
          { "width", mmrl.int_or_none(nn(thumbnail.width)) },
          { "height", mmrl.int_or_none(nn(thumbnail.height)) },
        })
      end
    end
  end

  local title = first_of(data, { "title", "grid_title" })
  if title == nil then title = "" end
  local attribution = tbl(data.closeup_attribution)
  local pin_join = tbl(data.pin_join)
  local info = {
    title = mmrl.strip_or_none(title),
    description = str(first_of(data, { "seo_description", "description" })),
    timestamp = mmrl.unified_timestamp(str(nn(data.created_at))),
    thumbnails = thumbnails,
    uploader = attribution and str(nn(attribution.full_name)) or nil,
    uploader_id = attribution and mmrl.str_or_none(nn(attribution.id)) or nil,
    repost_count = mmrl.int_or_none(nn(data.repin_count)),
    comment_count = mmrl.int_or_none(nn(data.comment_count)),
    categories = pin_join and list_of(nn(pin_join.visual_annotation)) or nil,
    tags = list_of(nn(data.hashtags)),
  }

  local domain = data.domain
  if domain == nil then domain = "" end
  if type(domain) ~= "string" then type_error("'" .. python_type(domain) .. "' object has no attribute 'lower'") end
  local embed = tbl(data.embed)
  local embed_src = embed and not list_of(embed) and nn(embed.src)
  if domain:lower() ~= "uploaded by user" and embed_src ~= nil and embed_src ~= "" and embed_src ~= false then
    if not info.title or info.title == "" then info.title = nil end
    info.type = "url"
    info.transparent = true
    info.url = embed_src
    return info
  end

  local urls = {}
  local formats = {}
  local duration
  local list = video_list(data)
  for _, format_id in ipairs(mmrl.keys(list)) do
    local format_dict = tbl(list[format_id])
    local format_url = format_dict and not list_of(format_dict) and mmrl.url_or_none(nn(format_dict.url))
    if format_url and not urls[format_url] then
      urls[format_url] = true
      duration = mmrl.float_or_none(nn(format_dict.duration), 1000)
      local ext = mmrl.determine_ext(format_url)
      if format_id:lower():find("hls", 1, true) or ext == "m3u8" then
        for _, f in ipairs(m3u8_formats(format_url, mmrl.str_or_none(video_id), format_id)) do formats[#formats + 1] = f end
      else
        formats[#formats + 1] = {
          kind = "video",
          url = format_url,
          format_id = format_id,
          width = mmrl.int_or_none(nn(format_dict.width)),
          height = mmrl.int_or_none(nn(format_dict.height)),
          duration = duration,
        }
      end
    end
  end

  info.id = mmrl.str_or_none(video_id)
  info.media = formats
  info.duration = duration
  info.webpage_url = "https://www.pinterest.com/pin/" .. mmrl.str_or_none(video_id) .. "/"
  info.ie = "Pinterest"
  return info
end

local function extract_pin(url)
  local video_id = temp_id(url)
  local response = call_api("Pin", video_id, obj({ { "field_set_key", "unauth_react_main_pin" }, { "id", video_id } }), video_id)
  local data = index(response, "data", video_id)
  local info = extract_video(data, video_id)
  info.ie = nil
  return info
end

local function truthy_bookmark(v)
  return v ~= nil and v ~= mmrl.null and v ~= false and v ~= "" and v ~= 0
end

local function extract_collection(url)
  local m = mmrl.re_match(VALID, url)
  local username, slug = nn(m.username), nn(m.id)
  local board = index(call_api("Board", slug, obj({ { "slug", slug }, { "username", username } }), slug), "data", slug)
  local board_id = index(board, "id", slug)
  local board_key = mmrl.str_or_none(board_id)
  local options = obj({ { "board_id", board_id }, { "page_size", 250 } })
  local bookmark
  local entries = {}
  while true do
    if truthy_bookmark(bookmark) then options.bookmarks = { bookmark } end
    local board_feed = call_api("BoardFeed", board_key, options, slug)
    local feed = tbl(board_feed) and not list_of(board_feed) and board_feed or {}
    for _, item in ipairs(list_of(nn(feed.data)) or {}) do
      if tbl(item) and not list_of(item) and item.type == "pin" then
        local video_id = nn(item.id)
        if video_id ~= nil and video_id ~= "" and video_id ~= 0 and video_id ~= false then
          entries[#entries + 1] = extract_video(item, slug)
        end
      end
    end
    local next_bookmark = nn(feed.bookmark)
    -- yt-dlp asks again while Pinterest gives a bookmark; one that comes back unchanged would have it
    -- ask for the same page without end, and mmrl stops there.
    if not truthy_bookmark(next_bookmark) or next_bookmark == bookmark then break end
    bookmark = next_bookmark
  end
  return {
    type = "playlist", id = board_key, title = str(nn(board.name)), entries = entries,
  }
end

return {
  name = NAME,
  key = NAME == "Pinterest" and "Pinterest" or "PinterestCollection",
  hosts = HOSTS,
  urls = { VALID },
  variants = (not VARIANT) and { "PinterestCollection" } or nil,
  extract = NAME == "Pinterest" and extract_pin or extract_collection,
}
