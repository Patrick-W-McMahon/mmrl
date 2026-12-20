-- SoundCloud search ("scsearch:<query>"), as yt-dlp's SoundcloudSearchIE finds tracks.

-- The part every SoundCloud adapter shares, as yt-dlp's SoundcloudBaseIE: the client id the
-- site's scripts carry, the API calls made with it, sign-in by token and the artwork sizes.
-- Each adapter runs in its own Lua state, so every soundcloud*.lua file but
-- soundcloud-embed.lua carries this same block; keep the copies the same.

local API_V2_BASE = "https://api-v2.soundcloud.com/"
local BASE_URL = "https://soundcloud.com/"
local VERIFY_AUTH_TOKEN = "https://api-auth.soundcloud.com/connect/session?client_id="

local client_id
-- yt-dlp's _HEADERS: the Authorization header once a token is verified.
local auth_headers = {}

local function nn(v)
  if v == mmrl.null then return nil end
  return v
end

local function str(v)
  if type(v) == "string" then return v end
  return nil
end

local function tbl(v)
  if type(v) == "table" and v ~= mmrl.null then return v end
  return nil
end

local function truthy(v)
  if v == nil or v == mmrl.null or v == false or v == 0 or v == "" then return false end
  if type(v) == "table" then return next(v) ~= nil end
  return true
end

local function headers_copy()
  local h = {}
  for k, v in pairs(auth_headers) do h[k] = v end
  return h
end

-- _store_client_id: kept in the cache for the next run.
local function store_client_id(id)
  mmrl.cache_store("soundcloud", "client_id", id)
end

-- _update_client_id: the main page's scripts, last first, until one names the client id.
local function update_client_id()
  mmrl.report("Downloading main page")
  local page = mmrl.fetch("https://soundcloud.com/", { require_ok = true, note = "Unable to download webpage" })
  local srcs = mmrl.re_findall([=[<script[^>]+src="([^"]+)"]=], page.body)
  for i = #srcs, 1, -1 do
    mmrl.report("Downloading JS asset")
    local r = mmrl.fetch(srcs[i], { fatal = false })
    if r and r.body ~= "" then
      local id = mmrl.search_regex([=[client_id\s*:\s*"([0-9a-zA-Z]{32})"]=], r.body, "client id", { default = mmrl.null })
      if id ~= nil and id ~= mmrl.null then
        client_id = id
        store_client_id(id)
        return
      end
    end
  end
  mmrl.fail("Unable to extract client id", nil, { expected = false })
end

-- _initialize_pre_login: the cached client id, or a new one.
local function ensure_client_id()
  if client_id then return end
  local cached = mmrl.cache_load("soundcloud", "client_id")
  if type(cached) == "number" and cached ~= 0 then cached = tostring(cached) end
  if type(cached) == "string" and cached ~= "" then
    client_id = cached
    return
  end
  update_client_id()
end

-- yt-dlp's update_url_query with the client id: kept where the query already has it, else last.
local function with_client_id(url, query)
  local pairs_list, seen = {}, false
  for _, kv in ipairs(query or {}) do
    if kv[1] == "client_id" then
      pairs_list[#pairs_list + 1] = { "client_id", client_id }
      seen = true
    else
      pairs_list[#pairs_list + 1] = kv
    end
  end
  if not seen then pairs_list[#pairs_list + 1] = { "client_id", client_id } end
  return mmrl.update_url_query(url, pairs_list)
end

-- _call_api: the JSON, or nil and the response the API refused. A 401 or 403 on the first
-- try means the client id is stale: get a new one and ask again, as yt-dlp does.
-- impersonate: the request would like a browser's TLS, which mmrl only warns about.
local function call_api(url, video_id, note, query, impersonate)
  note = note or "Downloading JSON metadata"
  for attempt = 1, 2 do
    if video_id then mmrl.report(video_id .. ": " .. note) else mmrl.report(note) end
    local r = mmrl.fetch(with_client_id(url, query), { headers = headers_copy(), impersonate = impersonate or nil })
    if r.status >= 200 and r.status < 300 then
      return mmrl.json_decode(r.body)
    end
    if attempt == 1 and (r.status == 401 or r.status == 403) then
      store_client_id(nil)
      update_client_id()
    else
      return nil, r
    end
  end
end

local function api_error(r, video_id, fatal)
  return mmrl.http_error(r, { note = "Unable to download JSON metadata", video_id = video_id, fatal = fatal })
end

local function call_api_or_fail(url, video_id, note, query, impersonate)
  local data, r = call_api(url, video_id, note, query, impersonate)
  if r then api_error(r, video_id) end
  return data
end

-- _verify_oauth_token
local function verify_oauth_token(token)
  mmrl.report("Verifying login token...")
  local r = mmrl.fetch(VERIFY_AUTH_TOKEN .. client_id, {
    method = "POST",
    body = mmrl.json_encode({ session = { access_token = token } }),
    headers = { ["Content-Type"] = "application/x-www-form-urlencoded" },
    fatal = false,
  })
  if r then
    auth_headers.Authorization = "OAuth " .. token
    mmrl.report("Logging in")
  else
    mmrl.warn("Provided authorization token is invalid. Continuing as guest")
  end
end

-- _perform_login: an OAuth token given as the password of the user "oauth".
local function login(username, password)
  ensure_client_id()
  if username ~= "oauth" then
    mmrl.fail('Login using username and password is not currently supported. ' ..
      'Use "--username oauth --password <oauth_token>" to login using an oauth token, ' ..
      'or else ' .. mmrl.login_hint("cookies"))
  end
  if next(auth_headers) then return end
  verify_oauth_token(password or "")
end

-- _initialize_pre_login and _real_initialize: the client id, then a token from the
-- oauth_token cookie when no sign-in gave one.
local function initialize()
  ensure_client_id()
  if next(auth_headers) then return end
  local token = mmrl.get_cookies(BASE_URL).oauth_token
  if token and token ~= "" then verify_oauth_token(token) end
end

local IMAGE_REPL_RE = [=[-[0-9a-z]+\.(?P<ext>jpg|png)]=]
local ARTWORK_MAP = {
  { "mini", 16 }, { "tiny", 20 }, { "small", 32 }, { "badge", 47 }, { "t67x67", 67 },
  { "large", 100 }, { "t300x300", 300 }, { "crop", 400 }, { "t500x500", 500 }, { "original", 0 },
}

-- _extract_thumbnails: every size the artwork (or else the uploader's avatar) comes in.
local function extract_thumbnails(info)
  local artwork_url = mmrl.url_or_none(nn(info.artwork_url))
  local user = tbl(info.user) or {}
  local thumbnail_url = artwork_url or mmrl.url_or_none(nn(user.avatar_url))
  if not thumbnail_url then return nil end
  local m = mmrl.re_search(IMAGE_REPL_RE, thumbnail_url)
  if not m then return { { url = thumbnail_url } } end
  local thumbnails = {}
  for _, entry in ipairs(ARTWORK_MAP) do
    local image_id, size = entry[1], entry[2]
    -- SoundCloud serves JPEG whatever the URL says, except for the original.
    local ext = image_id == "original" and m.ext or "jpg"
    local thumbnail = { id = image_id, url = mmrl.re_sub(IMAGE_REPL_RE, "-" .. image_id .. "." .. ext, thumbnail_url) }
    if image_id == "tiny" and not artwork_url then
      size = 18
    elseif image_id == "original" then
      thumbnail.preference = 10
      mmrl.report(mmrl.str_or_none(info.id) .. ": Checking thumbnail extension")
      local r = mmrl.fetch(thumbnail.url, { method = "HEAD", fatal = false, warn = false, headers = headers_copy() })
      if not r then
        ext = ext == "png" and "jpg" or "png"
        thumbnail.url = mmrl.re_sub(IMAGE_REPL_RE, "-" .. image_id .. "." .. ext, thumbnail_url)
      end
    end
    if size ~= 0 then
      thumbnail.width = size
      thumbnail.height = size
    end
    thumbnails[#thumbnails + 1] = thumbnail
  end
  return thumbnails
end

-- _TAGS_RE: quoted tags keep their spaces.
local function tags_of(tag_list)
  if type(tag_list) ~= "string" then return nil end
  local tags = {}
  for _, groups in ipairs(mmrl.re_findall([=["([^"]+)"|([^ ]+)]=], tag_list)) do
    for _, g in ipairs(groups) do
      if g ~= "" then tags[#tags + 1] = g end
    end
  end
  if #tags == 0 then return nil end
  return tags
end

-- ('x', {str}, filter, all, filter): a list of the one value, or nothing.
local function one_list(v)
  if type(v) == "string" and v ~= "" then return { v } end
  return nil
end
-- (end of the shared block)

-- The track block, as soundcloud.lua carries it, for what a search result knows of a track.

local VALID = [=[^(?:https?://)?(?:(?:(?:www\.|m\.)?soundcloud\.com/(?!stations/track)(?P<uploader>[\w\d-]+)/(?!(?:tracks|albums|sets(?:/.+?)?|reposts|likes|spotlight|comments)/?(?:$|[?#]))(?P<title>[\w\d-]+)(?:/(?P<token>(?!(?:albums|sets|recommended))[^?]+?))?(?:[?].*)?$)|(?:api(?:-v2)?\.soundcloud\.com/tracks/(?:soundcloud%3Atracks%3A)?(?P<track_id>\d+)(?:/?\?secret_token=(?P<secret_token>[^&]+))?))]=]

local DEFAULT_FORMATS = { "http_aac", "hls_aac", "http_opus", "hls_opus", "http_mp3", "hls_mp3" }

-- A 429 from the API, which the retry loop in extract catches.
local RATE_LIMIT = setmetatable({}, { __tostring = function() return "HTTP Error 429: Too Many Requests" end })

-- _is_requested: the formats extractor argument, with * as a wildcard; "default" is
-- DEFAULT_FORMATS.
local requested_patterns
local function is_requested(short_identifier)
  if not requested_patterns then
    requested_patterns = {}
    for _, pattern in ipairs(mmrl.configuration_arg("formats", { "default" }, { ie_key = "soundcloud" })) do
      if pattern == "default" then
        for _, f in ipairs(DEFAULT_FORMATS) do requested_patterns[#requested_patterns + 1] = mmrl.re_escape(f) end
      else
        local escaped = mmrl.re_escape(pattern):gsub("\\%*", ".*")
        requested_patterns[#requested_patterns + 1] = escaped
      end
    end
  end
  for _, p in ipairs(requested_patterns) do
    if mmrl.re_fullmatch(p, short_identifier) then return true end
  end
  return false
end

local function int_or_none(v) return mmrl.int_or_none(nn(v)) end
local function timestamp_of(v) return str(v) and mmrl.unified_timestamp(v) or nil end

-- The original file the uploader allows downloads of: the download API's redirect, checked
-- with a HEAD request.
local function original_format(track_id, query, format_urls)
  mmrl.report(track_id .. ": Downloading original download format info JSON")
  local r = mmrl.fetch(mmrl.update_url_query(API_V2_BASE .. "tracks/" .. track_id .. "/download", query),
    { headers = headers_copy() })
  local download_data
  if r.status >= 200 and r.status < 300 then
    download_data = mmrl.json_decode(r.body)
  elseif r.status == 401 then
    mmrl.warn("Original download format is only available for registered users. " .. mmrl.login_hint())
  elseif r.status == 403 then
    mmrl.debug("Original download format is not available for this client")
  elseif r.status == 429 then
    error(RATE_LIMIT, 0)
  else
    api_error(r, track_id, false)
  end
  local redirect_url = tbl(download_data) and mmrl.url_or_none(nn(download_data.redirectUri))
  if not redirect_url then return nil end
  mmrl.report(track_id .. ": Checking original download format availability")
  local h = mmrl.fetch(redirect_url, {
    method = "HEAD", fatal = false, note = "Original download format is not available", video_id = track_id,
  })
  if not h then return nil end
  format_urls[h.url] = true
  return {
    format_id = "download",
    kind = "audio",
    ext = mmrl.urlhandle_detect_ext(h),
    filesize = mmrl.int_or_none(h.headers["content-length"]),
    url = h.url,
    quality = 10,
    format_note = "Original",
    vcodec = "none",
  }
end

-- _extract_info_dict
local function extract_info_dict(info, secret_token, flat)
  local track_id = mmrl.str_or_none(info.id)
  local format_urls = {}
  local formats = {}
  local has_drm = false
  local query = { { "client_id", client_id } }
  if secret_token then query[#query + 1] = { "secret_token", secret_token } end

  if not flat and truthy(info.downloadable) and truthy(info.has_downloads_left) then
    local f = original_format(track_id, query, format_urls)
    if f then formats[#formats + 1] = f end
  end

  local transcodings = tbl(tbl(info.media) and info.media.transcodings) or {}
  -- A search lists tracks with what it knows of them, and no formats (extract_flat).
  if flat then transcodings = {} end
  for _, t in ipairs(transcodings) do
    if tbl(t) and mmrl.url_or_none(nn(t.url)) and truthy(t.preset) then
      local format_url = t.url
      local preset = mmrl.str_or_none(t.preset)
      local preset_base = preset:match("^([^_]*)")
      local protocol = str(tbl(t.format) and t.format.protocol)
      if not protocol or protocol == "" then protocol = "http" end
      local skip = false
      if protocol:sub(1, 4) == "ctr-" or protocol:sub(1, 4) == "cbc-" then
        has_drm = true
        skip = true
      end
      if not skip then
        if protocol == "progressive" then protocol = "http" end
        if protocol ~= "hls" and format_url:find("/hls", 1, true) then protocol = "hls" end
        if protocol == "encrypted-hls" or format_url:find("/encrypted-hls", 1, true) then protocol = "hls-aes" end
        local short_identifier = protocol .. "_" .. preset_base
        if preset_base == "abr" then
          mmrl.debug('Skipping broken "' .. short_identifier .. '" format')
          skip = true
        elseif not is_requested(short_identifier) then
          mmrl.debug('"' .. short_identifier .. '" is not a requested format, skipping')
          skip = true
        elseif protocol == "hls-aes" then
          -- mmrl does not download encrypted streams, even when asked for them by name.
          mmrl.debug('Skipping encrypted "' .. short_identifier .. '" format')
          has_drm = true
          skip = true
        end
      end
      local stream_url
      if not skip then
        local data, r = call_api(format_url, track_id, "Downloading " .. protocol .. "_" .. preset_base .. " format info JSON", query)
        if r then
          if r.status == 404 then
            mmrl.warn(protocol .. "_" .. preset_base .. " format not found", track_id)
            skip = true
          elseif r.status == 429 then
            error(RATE_LIMIT, 0)
          else
            api_error(r, track_id)
          end
        else
          stream_url = tbl(data) and mmrl.url_or_none(nn(data.url))
        end
      end
      if not skip and (not stream_url or format_urls[stream_url]) then skip = true end
      if not skip then
        format_urls[stream_url] = true
        local mime_type = str(tbl(t.format) and t.format.mime_type)
        local codec = mime_type and nn(mmrl.search_regex([=[codecs="([^"]+)"]=], mime_type, "codec", { default = mmrl.null }))
        local ext = ({ mp4a = "m4a", opus = "opus" })[codec and codec:sub(1, 4) or ""]
        if not ext then ext = mmrl.mimetype2ext(mime_type, mmrl.null) end
        if not ext or ext == "m3u8" then ext = preset_base end

        local is_premium = t.quality == "hq"
        local abr_text = nn(mmrl.search_regex([=[(\d+)k$]=], preset, "abr", { default = mmrl.null }))
        if not abr_text then
          abr_text = nn(mmrl.search_regex([=[\.(\d+)\.(?:opus|mp3)[/?]]=], stream_url, "abr", { default = mmrl.null }))
        end
        local abr
        if abr_text and abr_text ~= "" then
          abr = mmrl.int_or_none(abr_text)
        elseif is_premium and preset:find("aac", 1, true) then
          abr = 256
        end
        local is_preview = truthy(t.snipped) or format_url:find("/preview/", 1, true)
          or mmrl.re_search([=[/(?:preview|playlist)/0/30/]=], stream_url)
        local quality = -1
        if is_premium then quality = 5 elseif abr and abr >= 160 then quality = 0 end

        formats[#formats + 1] = {
          format_id = mmrl.join_nonempty({ protocol, preset, is_preview and "preview" or nil }, { delim = "_" }),
          kind = "audio",
          url = stream_url,
          ext = ext,
          acodec = codec,
          vcodec = "none",
          abr_kbps = abr,
          protocol = (protocol == "hls" or protocol == "hls-aes") and "hls" or "http",
          protocol_name = protocol == "http" and "http" or nil,
          container = ext == "m4a" and "m4a_dash" or nil,
          quality = quality,
          format_note = is_premium and "Premium" or nil,
          preference = is_preview and -10 or nil,
        }
      end
    end
  end

  if #formats == 0 then
    if has_drm then mmrl.raise_no_formats("This video is DRM protected", track_id) end
    if info.policy == "BLOCK" then mmrl.geo_restricted(nil, nil, { metadata_available = true }) end
  end

  local user = tbl(info.user) or {}
  local uploader_id = mmrl.str_or_none(nn(user.id))
  if uploader_id == nil then uploader_id = mmrl.str_or_none(nn(user.permalink)) end
  local like_count = int_or_none(info.favoritings_count)
  if like_count == nil then like_count = int_or_none(info.likes_count) end
  local publisher = tbl(info.publisher_metadata) or {}
  return {
    uploader = str(user.username),
    uploader_id = uploader_id,
    uploader_url = mmrl.url_or_none(nn(user.permalink_url)),
    timestamp = timestamp_of(info.created_at),
    title = str(info.title),
    track = str(info.title),
    description = str(info.description),
    duration = mmrl.float_or_none(nn(info.duration), 1000),
    webpage_url = mmrl.url_or_none(nn(info.permalink_url)),
    license = str(info.license),
    view_count = int_or_none(info.playback_count),
    like_count = like_count,
    comment_count = int_or_none(info.comment_count),
    repost_count = int_or_none(info.reposts_count),
    release_timestamp = timestamp_of(info.release_date),
    modified_timestamp = timestamp_of(info.last_modified),
    genres = one_list(info.genre),
    tags = tags_of(info.tag_list),
    artists = one_list(publisher.artist),
    id = track_id,
    thumbnails = extract_thumbnails(info),
    media = formats,
  }
end


local MAX_RESULTS_PER_PAGE = 200

-- One page of results: each track as a "url" entry for soundcloud.lua, with what the
-- search already knows about it, as yt-dlp's _get_collection gives them.
local function search_page(url, query, n)
  local data, r = call_api(url, query, "Downloading page " .. n)
  if r then mmrl.http_error(r, { note = "Unable to download API page", video_id = query }) end
  local entries = {}
  for _, item in ipairs(tbl(tbl(data) and data.collection) or {}) do
    if truthy(item) then
      local uri = nn(item.uri)
      if uri == nil then mmrl.fail("The search result has no uri", query, { expected = false }) end
      local entry = extract_info_dict(item, nil, true)
      entry.media = nil
      entry.type = "url"
      entry.url = uri
      entry.ie = "soundcloud"
      entries[#entries + 1] = entry
    end
  end
  local next_url = str(tbl(data) and data.next_href)
  local result = { type = "playlist", entries = entries }
  if next_url and next_url ~= "" then
    result.next_page = mmrl.json_encode({ url = next_url, q = query, n = n + 1 })
  end
  return result
end

return {
  name = "soundcloud:search",
  key = "SoundcloudSearch",
  hosts = {},
  search_prefix = "scsearch",
  initialize = initialize,
  -- No hosts: the adapter is reached only through its search prefix.
  extract = function() return nil end,
  search = function(query, limit)
    local per_page = MAX_RESULTS_PER_PAGE
    if limit and limit < per_page then per_page = limit end
    local url = mmrl.update_url_query(API_V2_BASE .. "search/tracks", {
      { "limit", tostring(per_page) }, { "q", query }, { "linked_partitioning", "1" }, { "offset", "0" },
    })
    -- As with the track lists, the first page is read as the entries are, through page().
    return { type = "playlist", id = query, title = query, entries = {},
             next_page = mmrl.json_encode({ url = url, q = query, n = 1 }) }
  end,
  page = function(token)
    local t = mmrl.json_decode(token)
    return search_page(t.url, t.q, t.n)
  end,
}
