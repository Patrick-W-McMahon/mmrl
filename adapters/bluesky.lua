-- Bluesky posts (bsky.app/profile/<handle>/post/<id>), as yt-dlp's BlueskyIE reads them: the post from
-- Bluesky's public API, its video as an HLS playlist and as the original file from the author's data
-- server, its captions, and a link it shares to another site as that site's page. A post that quotes
-- another post gives that post's video too.

local VALID = [[https?://(?:www\.)?(?:bsky\.app|main\.bsky\.dev)/profile/(?P<handle>[\w.:%-]+)/post/(?P<id>\w+)]]
local BLOB_URL_TMPL = "%s/xrpc/com.atproto.sync.getBlob"

local function nn(v)
  if v == mmrl.null then return nil end
  return v
end

-- A JSON list (a table with no keys but 1..n).
local function is_list(v)
  return type(v) == "table" and v ~= mmrl.null and mmrl.json_encode(v):sub(1, 1) == "["
end

local function is_dict(v)
  return type(v) == "table" and v ~= mmrl.null and not is_list(v)
end

local function str(v)
  if type(v) == "string" then return v end
  return nil
end

-- Follows a traverse_obj path of dict keys and list indexes (counted from 0, as in Python).
local function get(root, ...)
  local v = root
  for _, key in ipairs({ ... }) do
    if math.type(key) == "integer" then
      if not is_list(v) then return nil end
      v = nn(v[key + 1])
    else
      if not is_dict(v) then return nil end
      v = nn(v[key])
    end
    if v == nil then return nil end
  end
  return v
end

local function path(...)
  local out = {}
  for _, part in ipairs({ ... }) do
    for _, key in ipairs(part) do out[#out + 1] = key end
  end
  return out
end

local function at(root, keys, ...)
  return get(root, table.unpack(path(keys, { ... })))
end

-- A KeyError in an extractor, as yt-dlp's extract() reports it.
local function key_error(key, error_id)
  mmrl.fail((error_id and error_id .. ": " or "") .. "An extractor error has occurred. (caused by KeyError('" .. key .. "'))",
    nil, { expected = false, bare = true })
end

local function type_error(text)
  mmrl.fail(text, nil, { expected = true, bare = true })
end

local function python_type(v)
  if v == nil or v == mmrl.null then return "NoneType" end
  if type(v) == "boolean" then return "bool" end
  if math.type(v) == "integer" then return "int" end
  if type(v) == "number" then return "float" end
  if type(v) == "string" then return "str" end
  if is_list(v) then return "list" end
  return "dict"
end

-- value[key] as Python reads it, with Python's errors.
local function index(value, key, error_id)
  if type(value) == "string" then type_error("string indices must be integers, not 'str'") end
  if is_list(value) then type_error("list indices must be integers or slices, not str") end
  if not is_dict(value) then type_error("'" .. python_type(value) .. "' object is not subscriptable") end
  local v = value[key]
  if v == nil then key_error(key, error_id) end
  return v
end

local function profile_url(handle)
  if type(handle) ~= "string" or handle == "" then return nil end
  return "https://bsky.app/profile/" .. handle
end

-- _get_service_endpoint: the author's data server, from their DID document.
local function service_endpoint(did, video_id)
  local url
  if did:sub(1, 8) == "did:web:" then
    url = "https://" .. did:sub(9) .. "/.well-known/did.json"
  else
    url = "https://plc.directory/" .. did
  end
  mmrl.report(video_id .. ": Fetching service endpoint")
  local r = mmrl.fetch(url, { fatal = false, note = "Falling back to bsky.social", video_id = video_id })
  local ok, services = false, nil
  if r then ok, services = pcall(mmrl.json_decode, r.body) end
  if ok then
    local service = get(services, "service")
    local items = {}
    if is_list(service) then
      for i = 1, #service do items[#items + 1] = nn(service[i]) end
    elseif is_dict(service) then
      for _, k in ipairs(mmrl.keys(service)) do items[#items + 1] = nn(service[k]) end
    end
    for _, x in ipairs(items) do
      if is_dict(x) and nn(x.type) == "AtprotoPersonalDataServer" then
        local endpoint = mmrl.url_or_none(nn(x.serviceEndpoint))
        if endpoint then return endpoint end
      end
    end
  end
  return "https://bsky.social"
end

local function blob_url(endpoint, did, cid)
  return mmrl.update_url_query(BLOB_URL_TMPL:format(endpoint), { { "did", did }, { "cid", cid } })
end

local function age_limit(labels)
  for _, label in ipairs(is_list(labels) and labels or {}) do
    local val = get(label, "val")
    if val == "sexual" or val == "porn" or val == "graphic-media" then return 18 end
  end
  return nil
end

local function tags(labels)
  local out, seen = {}, {}
  if is_list(labels) then
    for i = 1, #labels do
      local val = str(get(labels[i], "val"))
      if val and not seen[val] then
        seen[val] = true
        out[#out + 1] = val
      end
    end
  end
  return out
end

-- _extract_videos: what one place in a post holds, a link to another site, a video, or both.
local function extract_videos(root, video_id, embed_path, record_path, record_subpath)
  embed_path = embed_path or { "embed" }
  record_path = record_path or { "record" }
  record_subpath = record_subpath or { "embed" }

  local entries = {}
  local external_uri = mmrl.url_or_none(at(root, path(record_path, record_subpath), "external", "uri"))
    or mmrl.url_or_none(at(root, embed_path, "external", "uri"))
  if external_uri then entries[#entries + 1] = { type = "url", url = external_uri, ie = false } end

  local playlist = mmrl.url_or_none(at(root, embed_path, "playlist"))
  if not playlist then return entries end

  local formats, subtitles = {}, mmrl.ordered()
  mmrl.report(video_id .. ": Downloading m3u8 information")
  local r = mmrl.fetch(playlist, { fatal = false, note = "Failed to download m3u8 information", video_id = video_id })
  if r then
    local media, subs = mmrl.m3u8_formats(r.body, r.url, { id = "hls", ext = "mp4" })
    for _, f in ipairs(media or {}) do formats[#formats + 1] = f end
    for _, lang in ipairs(subs and mmrl.keys(subs) or {}) do subtitles[lang] = subs[lang] end
  end

  local video_cid = str(at(root, embed_path, "cid"))
  if video_cid == nil then video_cid = str(at(root, path(record_path, record_subpath), "video", "ref", "$link")) end
  local did = str(get(root, "author", "did"))

  if did and did ~= "" and video_cid and video_cid ~= "" then
    local endpoint = service_endpoint(did, video_id)
    local blob = { kind = "video", format_id = "blob", quality = 1, url = blob_url(endpoint, did, video_cid) }
    local aspect = at(root, embed_path, "aspectRatio")
    if is_dict(aspect) then
      blob.width = mmrl.int_or_none(nn(aspect.width))
      blob.height = mmrl.int_or_none(nn(aspect.height))
    end
    local video = at(root, path(record_path, record_subpath), "video")
    if is_dict(video) then
      blob.filesize = mmrl.int_or_none(nn(video.size))
      local mime = str(nn(video.mimeType))
      blob.ext = mime and mmrl.mimetype2ext(mime) or nil
    end
    formats[#formats + 1] = blob

    local captions = at(root, path(record_path, record_subpath), "captions")
    for _, sub_data in ipairs(is_list(captions) and captions or {}) do
      local link = get(sub_data, "file", "ref", "$link")
      if link ~= nil and link ~= false and link ~= "" and link ~= 0 then
        local lang = nn(sub_data.lang)
        if lang == nil or lang == "" or lang == false or lang == 0 then lang = "und" end
        local list = subtitles[lang] or {}
        local mime = str(get(sub_data, "file", "mimeType"))
        list[#list + 1] = { url = blob_url(endpoint, did, link), ext = mime and mmrl.mimetype2ext(mime) or nil }
        subtitles[lang] = list
      end
    end
  end

  local uri = str(get(root, "uri"))
  local text = at(root, record_path, "text")
  local title
  if type(text) == "string" then title = mmrl.truncate_string((text:gsub("\n", " ")), 72) end
  local alt = str(at(root, embed_path, "alt"))
  local description = str(text)
  local handle = str(get(root, "author", "handle"))
  local labels = get(root, "labels")
  entries[#entries + 1] = {
    id = uri and mmrl.url_basename(uri) or video_id,
    media = formats,
    subtitles = subtitles,
    thumbnail = mmrl.url_or_none(at(root, embed_path, "thumbnail")),
    alt_title = alt ~= "" and alt or nil,
    uploader = str(get(root, "author", "displayName")),
    uploader_id = handle,
    uploader_url = profile_url(handle),
    channel_id = did,
    channel_url = profile_url(did),
    like_count = mmrl.int_or_none(get(root, "likeCount")),
    repost_count = mmrl.int_or_none(get(root, "repostCount")),
    comment_count = mmrl.int_or_none(get(root, "replyCount")),
    timestamp = mmrl.parse_iso8601(str(get(root, "indexedAt"))),
    tags = tags(labels),
    age_limit = age_limit(labels),
    description = description ~= "" and description or nil,
    title = title,
  }
  return entries
end

local function extract(url)
  local m = mmrl.re_match(VALID, url)
  if not m then return nil end
  local handle, video_id = m.handle, m.id

  local api = mmrl.update_url_query("https://public.api.bsky.app/xrpc/app.bsky.feed.getPostThread", {
    { "uri", "at://" .. handle .. "/app.bsky.feed.post/" .. video_id },
    { "depth", 0 },
    { "parentHeight", 0 },
  })
  mmrl.report(video_id .. ": Downloading JSON metadata")
  local r = mmrl.fetch(api, { require_ok = true, note = "Unable to download JSON metadata", video_id = video_id })
  local post = index(index(mmrl.json_decode(r.body), "thread", video_id), "post", video_id)

  local entries = {}
  local function add(list)
    for _, e in ipairs(list) do entries[#entries + 1] = e end
  end
  -- app.bsky.embed.video.view and app.bsky.embed.external.view
  add(extract_videos(post, video_id))
  -- app.bsky.embed.recordWithMedia.view
  add(extract_videos(post, video_id, { "embed", "media" }, nil, { "embed", "media" }))
  -- app.bsky.embed.record.view: the quoted post, or the record itself.
  local nested = get(post, "embed", "record", "record")
  if not is_dict(nested) then nested = get(post, "embed", "record") end
  if is_dict(nested) then add(extract_videos(nested, video_id, { "embeds", 0 }, { "value" })) end

  if #entries == 0 then mmrl.fail("No video could be found in this post", video_id) end
  if #entries == 1 then return entries[1] end
  for _, e in ipairs(entries) do
    if e.type ~= "url" then e.type = "video" end
  end
  return { type = "playlist", id = video_id, entries = entries }
end

return {
  name = "Bluesky",
  hosts = { "bsky.app", "www.bsky.app", "main.bsky.dev" },
  urls = { VALID },
  extract = extract,
}
