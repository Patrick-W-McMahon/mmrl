-- Vimeo videos (vimeo.com/<id>, player.vimeo.com/video/<id>, unlisted links with their
-- hash, channel and showcase pages that name one video), as yt-dlp's VimeoIE reads them:
-- the player config from the page or from Vimeo's API, its progressive files and its HLS
-- and DASH manifests, and the original upload for an account that may download it.
--
-- yt-dlp asks for vimeo.com pages with browser impersonation. mmrl does not impersonate a
-- browser: it warns as yt-dlp does when it has no impersonation target, and when Vimeo
-- refuses the request it says what yt-dlp says then. DASH formats that Vimeo protects
-- with DRM keep has_drm and are never picked.

-- This file also makes the adapters for the pages yt-dlp reads with VimeoIE's own code:
-- on-demand pages (VimeoOndemandIE, VimeoIE under another name and pattern), review pages
-- (VimeoReviewIE), VHX embeds (VHXEmbedIE) and Vimeo Pro pages (VimeoProIE). MMRL runs the
-- file again under each of those names.
local VARIANT = ...
local ONDEMAND = VARIANT == "vimeo:ondemand"
local NAME = VARIANT or "vimeo"
local VARIANTS = {
  ["vimeo:ondemand"] = { key = "VimeoOndemand", hosts = { "vimeo.com", "www.vimeo.com" },
    -- yt-dlp's VimeoOndemandIE._VALID_URL.
    valid = [[https?://(?:www\.)?vimeo\.com/ondemand/(?:[^/]+/)?(?P<id>[^/?#&]+)]] },
  ["vimeo:review"] = { key = "VimeoReview", hosts = { "vimeo.com" },
    valid = [[https?://vimeo\.com/(?P<user>[^/?#]+)/review/(?P<id>\d+)/(?P<hash>[\da-f]{10})]] },
  ["vhx:embed"] = { key = "VHXEmbed", hosts = { "embed.vhx.tv" },
    valid = [[https?://embed\.vhx\.tv/videos/(?P<id>\d+)]] },
  ["vimeo:event"] = { key = "VimeoEvent", hosts = { "vimeo.com", "www.vimeo.com" },
    valid = [[(?x)
        https?://(?:www\.)?vimeo\.com/event/(?P<id>\d+)(?:/
            (?:
                (?:embed/)?(?P<unlisted_hash>[\da-f]{10})|
                videos/(?P<video_id>\d+)
            )
        )?]] },
  ["vimeo:pro"] = { key = "VimeoPro", hosts = { "vimeopro.com", "www.vimeopro.com" },
    valid = [[https?://(?:www\.)?vimeopro\.com/[^/?#]+/(?P<slug>[^/?#]+)(?:(?:/videos?/(?P<id>[0-9]+)))?]] },
}
local VARIANT_NAMES = { "vimeo:ondemand", "vimeo:review", "vhx:embed", "vimeo:pro", "vimeo:event" }

-- yt-dlp's VimeoIE._VALID_URL.
local VALID = [=[(?x)
                     https?://
                         (?:
                             (?:
                                 www|
                                 player
                             )
                             \.
                         )?
                         vimeo\.com/
                         (?:
                             (?P<u>user)|
                             (?!(?:channels|album|showcase)/[^/?#]+/?(?:$|[?#])|[^/]+/review/|ondemand/)
                             (?:(?!event/).*?/)??
                             (?P<q>
                                 (?:
                                     play_redirect_hls|
                                     moogaloop\.swf)\?clip_id=
                             )?
                             (?:videos?/)?
                         )
                         (?P<id>[0-9]+)
                         (?(u)
                             /(?!videos|likes)[^/?#]+/?|
                             (?(q)|/(?P<unlisted_hash>[\da-f]{10}))?
                         )
                         (?:(?(q)[&]|(?(u)|/?)[?]).*?)?(?:[#].*)?$
    ]=]
-- yt-dlp's VimeoIE._VALID_URL, kept for the embeds a Vimeo Pro page holds.
local VIMEO_VALID = VALID
if VARIANT then VALID = VARIANTS[VARIANT].valid end

local LOGIN_URL = "https://vimeo.com/log_in"
local REFERER_HINT = "Cannot download embed-only video without embedding URL. Please call yt-dlp " ..
  "with the URL of the page that embeds this video."
local DCIP_MSG = "If you are using a data center IP or VPN/proxy, your IP may be blocked"

local CLIENT_ORDER = { "android", "web" }
local CLIENTS = {
  android = {
    cache_key = "oauth-token-android",
    cache_only = true,
    requires_auth = false,
    user_agent = "com.vimeo.android.videoapp (OnePlus, ONEPLUS A6003, OnePlus, Android 14/34 Version 11.8.1) " ..
      "Kotlin VimeoNetworking/3.12.0",
    fields = { "uri", "name", "description", "type", "link", "player_embed_url", "duration", "width",
      "language", "height", "embed", "created_time", "modified_time", "release_time", "content_rating",
      "content_rating_class", "rating_mod_locked", "license", "privacy", "pictures", "tags", "stats",
      "categories", "uploader", "metadata", "user", "files", "download", "app", "play", "status",
      "resource_key", "badge", "upload", "transcode", "is_playable", "has_audio" },
  },
  web = {
    cache_only = false,
    requires_auth = true,
    fields = { "config_url", "created_time", "description", "license",
      "metadata.connections.comments.total", "metadata.connections.likes.total",
      "release_time", "stats.plays" },
  },
}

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

-- str() of a JSON value, as Python's format() writes it.
local function pystr(v)
  if v == nil or v == mmrl.null then return "None" end
  if v == true then return "True" end
  if v == false then return "False" end
  if math.type(v) == "float" then
    if v == math.floor(v) and v > -1e16 and v < 1e16 then return string.format("%.1f", v) end
    return string.format("%.17g", v)
  end
  return tostring(v)
end

-- Whether Python's int() takes the value.
local function int_ok(v)
  if math.type(v) == "integer" or type(v) == "boolean" then return true end
  if math.type(v) == "float" then return v == v and v ~= math.huge and v ~= -math.huge end
  if type(v) == "string" then return v:match("^%s*[+-]?%d+%s*$") ~= nil end
  return false
end

local function id_of(url)
  local m = mmrl.re_match(VALID, url)
  return m and m.id or nil
end

-- ---- The shared part of yt-dlp's VimeoBaseInfoExtractor ----

local viewer_info
local oauth_tokens = {}
local default_client = "web"
local client_note_shown = false

local function logged_in()
  return mmrl.get_cookies("https://vimeo.com")["vimeo"] ~= nil
end

local function login_required(text, id, method)
  local hint = mmrl.login_hint(method)
  if hint ~= "" then text = text .. ". " .. hint end
  mmrl.fail(text, id)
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

local function client_arg()
  return nn(mmrl.configuration_arg("client", { mmrl.null }, { ie_key = "vimeo" })[1])
end

local function initialize()
  if logged_in() then return end
  -- A client named by the user is not replaced with a cached token's.
  if client_arg() then return end
  for _, name in ipairs(CLIENT_ORDER) do
    local config = CLIENTS[name]
    if config.cache_only then
      local key = config.cache_key
      if oauth_tokens[key] == nil then
        local token = mmrl.cache_load("vimeo", key)
        if truthy(token) then oauth_tokens[key] = token end
      end
      if truthy(oauth_tokens[key]) then
        default_client = name
        mmrl.debug("Found cached " .. name .. " token; using " .. name .. " as default API client")
        return
      end
    end
  end
end

local function requested_client(id)
  local client = client_arg()
  if client then
    if not CLIENTS[client] then
      mmrl.fail('Unsupported API client "' .. client .. '" requested. Supported clients are: ' ..
        table.concat(CLIENT_ORDER, ", "), id)
    end
    if not client_note_shown then
      client_note_shown = true
      mmrl.debug("Using " .. client .. " API client as specified by extractor argument")
    end
    return client
  end
  if logged_in() then return "web" end
  return default_client
end

local function fetch_oauth_token(client, id)
  if client == "web" then return "jwt " .. fetch_viewer_info(nil, id).jwt end
  local config = CLIENTS[client]
  local key = config.cache_key
  if not truthy(oauth_tokens[key]) then oauth_tokens[key] = mmrl.cache_load("vimeo", key) end
  if not truthy(oauth_tokens[key]) then
    -- mmrl, like yt-dlp, never asks Vimeo for a new token for this client.
    mmrl.fail("The " .. client .. " client is unable to fetch new OAuth tokens " ..
      "and is only intended for use with previously cached tokens", id)
  end
  return "Bearer " .. tostring(oauth_tokens[key])
end

-- _call_videos_api. With options.raw the response is returned as it came, for a caller that
-- reads a refused one; with options.fatal = false a refused one is a warning and nil; with
-- options.quiet a refused one is nil and the reason.
local function call_videos_api(video_id, unlisted_hash, path, options)
  local o = options or {}
  local client = o.force_client or requested_client(video_id)
  local config = CLIENTS[client]
  if config.requires_auth and not logged_in() then
    login_required("The " .. client .. " client only works when logged-in", video_id)
  end
  local headers = {
    Authorization = fetch_oauth_token(client, video_id),
    ["User-Agent"] = config.user_agent,
    Accept = "application/vnd.vimeo.*+json; version=3.4.10",
    ["Accept-Language"] = "en",
  }
  local query = { { "fields", table.concat(config.fields, ",") } }
  for _, pair in ipairs(o.query or {}) do
    local found = false
    for _, have in ipairs(query) do
      if have[1] == pair[1] then have[2], found = pair[2], true end
    end
    if not found then query[#query + 1] = pair end
  end
  local url = mmrl.join_nonempty({ "https://api.vimeo.com/videos",
    mmrl.join_nonempty({ video_id, unlisted_hash }, { delim = ":" }), path }, { delim = "/" })
  url = mmrl.update_url_query(url, query)
  mmrl.report(video_id .. ": Downloading " .. client .. " API JSON")
  local note = "Unable to download " .. client .. " API JSON"
  if o.raw then
    return mmrl.fetch(url, { headers = headers }), note
  end
  if o.quiet then
    local r, reason = mmrl.fetch(url, { headers = headers, fatal = false, warn = false, video_id = video_id, note = note })
    if not r then return nil, reason end
    return mmrl.json_decode(r.body)
  end
  local r = mmrl.fetch(url, { headers = headers, require_ok = o.fatal ~= false, fatal = o.fatal, note = note, video_id = video_id })
  if not r then return nil end
  return mmrl.json_decode(r.body)
end

local function download_json(url, video_id, note, errnote, options)
  local o = options or {}
  mmrl.report(video_id .. ": " .. (note or "Downloading JSON metadata"))
  local r = mmrl.fetch(url, {
    method = o.method, body = o.body, headers = o.headers,
    require_ok = o.fatal ~= false, fatal = o.fatal, expected_status = o.expected_status,
    note = errnote or "Unable to download JSON metadata", video_id = video_id,
  })
  if not r then return nil end
  if o.fatal == false then
    local ok, v = pcall(mmrl.json_decode, r.body)
    if not ok then return nil end
    return v
  end
  return mmrl.json_decode(r.body)
end

local function video_password(id)
  local password = mmrl.video_password()
  if password == nil then
    mmrl.fail("This video is protected by a password, use the --video-password option", id)
  end
  return password
end

local function verify_video_password(video_id, path)
  local password = video_password(video_id)
  local token = fetch_viewer_info(video_id).xsrft
  local url = mmrl.join_nonempty({ "https://vimeo.com", path, video_id }, { delim = "/" })
  mmrl.report(video_id .. ": Submitting video password")
  local r = mmrl.fetch(url .. "/password", {
    method = "POST",
    body = '{"password":' .. mmrl.json_encode(password) .. ',"token":' .. mmrl.json_encode(token) .. '}',
    headers = { Accept = "*/*", ["Content-Type"] = "application/json", Referer = url },
    impersonate = true,
  })
  if r.status < 200 or r.status >= 300 then
    if r.status == 418 then mmrl.fail("Wrong password", video_id) end
    mmrl.http_error(r, { note = "Unable to download webpage", video_id = video_id })
  end
end

local function merge_subtitles(target, subs)
  for _, lang in ipairs(mmrl.keys(subs or {})) do
    local have = target[lang]
    if not have then
      have = {}
      target[lang] = have
    end
    local seen = {}
    for _, s in ipairs(have) do seen[s.url] = true end
    for _, s in ipairs(subs[lang]) do
      if not seen[s.url] then
        have[#have + 1] = s
        seen[s.url] = true
      end
    end
  end
end

local function append_all(list, items)
  for _, v in ipairs(items or {}) do list[#list + 1] = v end
end

local LIVE_STATUS = { pending = "is_upcoming", active = "is_upcoming", started = "is_live", ended = "post_live" }
local QUALITIES = { "low", "medium", "high" }

-- _parse_config: what the player's config says about the video.
local function parse_config(config, video_id)
  local video = tbl(config.video)
  if not video then mmrl.fail("Unable to read the player config", video_id, { expected = false }) end
  local live_event = tbl(video.live_event) or {}
  local live_status = LIVE_STATUS[live_event.status]
  local is_live = live_status == "is_live"
  local request = tbl(config.request) or {}

  local formats = {}
  local subtitles = mmrl.ordered()

  local files = video.files
  if not truthy(files) then files = request.files end
  files = tbl(files) or {}
  for _, f in ipairs(tbl(files.progressive) or {}) do
    local u = str(f.url)
    if truthy(f.url) and u then
      formats[#formats + 1] = {
        kind = "video",
        url = u,
        format_id = "http-" .. pystr(f.quality),
        source_preference = 10,
        width = mmrl.int_or_none(nn(f.width)),
        height = mmrl.int_or_none(nn(f.height)),
        fps = mmrl.int_or_none(nn(f.fps)),
        bitrate_kbps = mmrl.int_or_none(nn(f.bitrate)),
      }
    end
  end

  local quality = mmrl.qualities(QUALITIES)
  for _, files_type in ipairs({ "hls", "dash" }) do
    local cdns = tbl((tbl(files[files_type]) or {}).cdns) or {}
    for _, cdn_name in ipairs(mmrl.keys(cdns)) do
      local cdn = tbl(cdns[cdn_name]) or {}
      local manifest_url = str(cdn.url)
      if truthy(cdn.url) and manifest_url then
        local format_id = files_type .. "-" .. cdn_name
        local manifests = {}
        if mmrl.re_search([[/sep/video/]], manifest_url) then
          manifests[1] = { format_id, (mmrl.re_sub([[/sep/video/]], "/video/", manifest_url)) }
          manifests[2] = { format_id .. "_sep", (mmrl.re_sub([[/sep/video/]], "/sep/video/", manifest_url)) }
        else
          manifests[1] = { format_id, manifest_url }
        end
        for _, pair in ipairs(manifests) do
          local f_id, m_url = pair[1], pair[2]
          if files_type == "hls" then
            mmrl.report(video_id .. ": Downloading " .. cdn_name .. " m3u8 information")
            local r = mmrl.fetch(m_url, { fatal = false, note = "Failed to download m3u8 information", video_id = video_id })
            if r then
              local fmts, subs = mmrl.m3u8_formats(r.body, r.url, { id = f_id, ext = "mp4", live = is_live })
              for _, f in ipairs(fmts or {}) do
                local m = mmrl.re_search([[audio-(low|medium|high)]], f.format_id or "")
                if m then f.quality = quality(m[1]) end
                formats[#formats + 1] = f
              end
              merge_subtitles(subtitles, subs)
            end
          else
            if m_url:find("json=1", 1, true) then
              local real = download_json(m_url, video_id, nil, nil, { fatal = false })
              real = tbl(real) and real.url
              if truthy(real) then m_url = real end
            end
            m_url = m_url:gsub("/master%.json", "/master.mpd")
            mmrl.report(video_id .. ": Downloading " .. cdn_name .. " MPD information")
            local r = mmrl.fetch(m_url, { fatal = false, note = "Failed to download MPD manifest", video_id = video_id })
            if r then
              local fmts, subs = mmrl.mpd_formats(r.body, r.url, { id = f_id })
              append_all(formats, fmts)
              merge_subtitles(subtitles, subs)
            end
          end
        end
      end
    end
  end

  local archive = tbl(live_event.archive) or {}
  local archive_url = str(archive.source_url)
  if truthy(archive.source_url) and archive_url and archive.status == "done" then
    formats[#formats + 1] = { kind = "video", format_id = "live-archive-source", url = archive_url, quality = 10 }
  end

  for _, tt in ipairs(tbl(request.text_tracks) or {}) do
    local lang = tostring(tt.lang)
    local list = subtitles[lang] or {}
    list[#list + 1] = { ext = "vtt", url = mmrl.urljoin("https://player.vimeo.com/", tt.url) }
    subtitles[lang] = list
  end

  local thumbnails = {}
  if not is_live then
    local thumbs = tbl(video.thumbs) or {}
    for _, key in ipairs(mmrl.keys(thumbs)) do
      local u = str(thumbs[key])
      if u then thumbnails[#thumbnails + 1] = { id = tostring(key), width = mmrl.int_or_none(key), url = u } end
    end
    for _, key in ipairs({ "thumbnail", "thumbnail_url" }) do
      local u = mmrl.url_or_none(nn(video[key]))
      if u then thumbnails[#thumbnails + 1] = { url = u } end
    end
  end

  local owner = tbl(video.owner) or {}
  local uploader_url = str(owner.url)
  local uploader_id
  if truthy(owner.url) and uploader_url then
    uploader_id = uploader_url:match("([^/]*)$")
  end

  local chapters = {}
  for _, c in ipairs(tbl((tbl(config.embed) or {}).chapters) or {}) do
    if tbl(c) and int_ok(c.timecode) then
      chapters[#chapters + 1] = { title = str(c.title), start_time = mmrl.int_or_none(c.timecode) }
    end
  end
  -- Python's sorted keeps the order of equal start times.
  for i = 2, #chapters do
    local c, j = chapters[i], i - 1
    while j >= 1 and (chapters[j].start_time or 0) > (c.start_time or 0) do
      chapters[j + 1] = chapters[j]
      j = j - 1
    end
    chapters[j + 1] = c
  end

  local ingest = tbl(live_event.ingest) or {}
  local release_timestamp = mmrl.parse_iso8601(nn(ingest.scheduled_start_time))
  if release_timestamp == nil then release_timestamp = mmrl.int_or_none(nn(ingest.start_time)) end

  return {
    id = mmrl.str_or_none(nn(video.id)) or video_id,
    title = nn(video.title),
    uploader = nn(owner.name),
    uploader_id = uploader_id,
    uploader_url = uploader_url,
    thumbnails = thumbnails,
    duration = mmrl.int_or_none(nn(video.duration)),
    chapters = (#chapters > 0) and chapters or nil,
    formats = formats,
    subtitles = subtitles,
    live_status = live_status,
    release_timestamp = release_timestamp,
    -- Vimeo's bitrates are not to be trusted, as yt-dlp notes.
    _format_sort_fields = { "quality", "res", "fps", "hdr:12", "source" },
  }
end

local function is_valid_url(url, video_id, item)
  if not (url:sub(1, 7) == "http://" or url:sub(1, 8) == "https://") then return true end
  mmrl.report(video_id .. ": Checking " .. item .. " URL")
  local r, reason = mmrl.fetch(url, { fatal = false, warn = false, truncate = true, max_bytes = 1, video_id = video_id })
  if r then return true end
  mmrl.report(video_id .. ": " .. item .. " URL is invalid, skipping: " .. tostring(reason))
  return false
end

-- _extract_original_format: the uploaded file, for an account that is signed in.
local function extract_original_format(url, video_id, unlisted_hash)
  if not logged_in() then return nil end
  local policy = mmrl.configuration_arg("original_format_policy", { "auto" }, { ie_key = "vimeo" })[1]
  if policy == "never" then return nil end

  local query = { { "action", "load_download_config" } }
  if unlisted_hash ~= nil then query[2] = { "unlisted_hash", unlisted_hash } end
  mmrl.report(video_id .. ": Loading download config JSON")
  local r, reason = mmrl.fetch(mmrl.update_url_query(url, query), {
    headers = { Accept = "application/json", ["X-Requested-With"] = "XMLHttpRequest" },
    fatal = false, warn = false, video_id = video_id,
  })
  local download_data
  if r then
    local ok, v = pcall(mmrl.json_decode, r.body)
    if ok then
      download_data = v
    else
      mmrl.debug("Unable to load download config JSON: " .. tostring(v))
    end
  else
    mmrl.debug("Unable to load download config JSON: " .. tostring(reason))
  end

  local source_file = tbl(tbl(download_data) and download_data.source_file) or {}
  local download_url = mmrl.url_or_none(nn(source_file.download_url))
  if download_url and not truthy(source_file.is_cold) and not truthy(source_file.is_defrosting) then
    local source_name = source_file.public_name
    if source_name == nil then source_name = "Original" end
    source_name = pystr(source_name)
    if is_valid_url(download_url, video_id, source_name .. " video") then
      local ext = str(source_file.extension)
      if not truthy(ext) then ext = mmrl.determine_ext(download_url, mmrl.null) end
      if not truthy(ext) or ext == mmrl.null then ext = "mp4" end
      return {
        kind = "video",
        url = download_url,
        ext = ext:lower(),
        width = mmrl.int_or_none(nn(source_file.width)),
        height = mmrl.int_or_none(nn(source_file.height)),
        filesize = mmrl.parse_filesize(nn(source_file.size)),
        format_id = source_name,
        quality = 1,
      }
    end
  end

  -- Asking for the privacy field alone is not rate-limited, as yt-dlp notes.
  local privacy_info, why = call_videos_api(video_id, unlisted_hash, nil,
    { force_client = "web", query = { { "fields", "privacy" } }, quiet = true })
  if not privacy_info then
    mmrl.debug("Unable to download privacy info: " .. tostring(why))
    return nil
  end
  local privacy = tbl(tbl(privacy_info) and privacy_info.privacy) or {}
  if privacy.download ~= true then
    local msg = video_id .. ": Vimeo says this video is not downloadable"
    if policy ~= "always" then
      mmrl.debug(msg .. ", so yt-dlp is not attempting to extract the original/source format. " ..
        'To try anyways, use --extractor-args "vimeo:original_format_policy=always"')
      return nil
    end
    mmrl.debug(msg .. "; attempting to extract original/source format anyways")
  end

  local original = call_videos_api(video_id, unlisted_hash, nil,
    { force_client = "web", query = { { "fields", "download" } }, fatal = false })
  for _, d in ipairs(tbl(tbl(original) and original.download) or {}) do
    local link = tbl(d) and str(d.link)
    if tbl(d) and truthy(d.link) and link and d.quality == "source" then
      local filename = (mmrl.parse_qs(link).filename or { "" })[1]
      local ext = nn(mmrl.determine_ext(filename:lower(), mmrl.null))
      if not truthy(ext) then
        mmrl.report(video_id .. ": Determining source extension")
        local h = mmrl.fetch(link, { method = "HEAD", fatal = false, video_id = video_id })
        ext = h and mmrl.urlhandle_detect_ext(h) or nil
      end
      local name = d.public_name
      if name == nil then name = "Original" end
      return {
        kind = "video",
        url = link,
        ext = truthy(ext) and ext or "unknown_video",
        format_id = pystr(name),
        width = mmrl.int_or_none(nn(d.width)),
        height = mmrl.int_or_none(nn(d.height)),
        fps = mmrl.int_or_none(nn(d.fps)),
        filesize = mmrl.int_or_none(nn(d.size)),
        quality = 1,
      }
    end
  end
  return nil
end

-- ---- yt-dlp's VimeoIE ----

local function verify_player_video_password(url, video_id, headers)
  local password = video_password(video_id)
  local parts = mmrl.urllib.urlsplit(url)
  parts.query = ""
  local check_url = mmrl.urllib.urlunsplit(parts) .. "/check-password"
  local h = {}
  for k, v in pairs(headers) do h[k] = v end
  h["Content-Type"] = "application/x-www-form-urlencoded"
  local checked = download_json(check_url, video_id, "Verifying the password", nil, {
    method = "POST", body = form({ { "password", mmrl.b64encode(password) } }), headers = h,
  })
  if checked == false then mmrl.fail("Wrong video password", video_id) end
  return checked
end

local function get_subtitles(video_id, unlisted_hash)
  local subs = mmrl.ordered()
  local tracks = call_videos_api(video_id, unlisted_hash, "texttracks", {
    query = { { "include_transcript", "true" },
      { "fields", "active,display_language,id,language,link,name,type,uri" } },
    fatal = false,
  })
  for _, tt in ipairs(tbl(tbl(tracks) and tracks.data) or {}) do
    local link = tbl(tt) and mmrl.url_or_none(nn(tt.link))
    if link then
      local lang = pystr(tt.language)
      local list = subs[lang] or {}
      list[#list + 1] = { url = link, ext = "vtt", name = str(tt.display_language) }
      subs[lang] = list
    end
  end
  return subs
end

-- _parse_api_response: the video as Vimeo's API describes it, for a client with no config URL.
local function parse_api_response(video, video_id, unlisted_hash)
  local formats, subtitles = {}, mmrl.ordered()
  local seen = {}
  local duration = mmrl.int_or_none(nn(video.duration))

  -- yt-dlp walks play itself, play.progressive, files and download, taking each
  -- value of an object or each item of a list that has a link.
  local files = {}
  local function add_files(x)
    x = tbl(x)
    if not x then return end
    local items = {}
    if x[1] ~= nil then
      items = x
    else
      for _, k in ipairs(mmrl.keys(x)) do items[#items + 1] = x[k] end
    end
    for _, f in ipairs(items) do
      if tbl(f) and mmrl.url_or_none(nn(f.link)) then files[#files + 1] = f end
    end
  end
  local play = tbl(video.play) or {}
  add_files(video.play)
  add_files(play.progressive)
  add_files(video.files)
  add_files(video.download)

  for _, file in ipairs(files) do
    local format_url = file.link
    if not seen[format_url] then
      seen[format_url] = true
      local q = file.quality
      local ext = mmrl.determine_ext(format_url)
      if q == "hls" or ext == "m3u8" then
        mmrl.report(video_id .. ": Downloading m3u8 information")
        local r = mmrl.fetch(format_url, { fatal = false, note = "Failed to download m3u8 information", video_id = video_id })
        if r then
          local fmts, subs = mmrl.m3u8_formats(r.body, r.url, { id = "hls", ext = "mp4" })
          append_all(formats, fmts)
          merge_subtitles(subtitles, subs)
        end
      elseif q == "dash" or ext == "mpd" then
        mmrl.report(video_id .. ": Downloading MPD manifest")
        local r = mmrl.fetch(format_url, { fatal = false, note = "Failed to download MPD manifest", video_id = video_id })
        if r then
          local fmts, subs = mmrl.mpd_formats(r.body, r.url, { id = "dash" })
          for _, f in ipairs(fmts or {}) do
            local parts = {}
            for p in ((f.format_id or "") .. "-"):gmatch("(.-)%-") do
              if #parts < 2 then parts[#parts + 1] = p end
            end
            local bits = { parts[1], parts[2] }
            local tbr = mmrl.int_or_none(f.bitrate_kbps)
            local all = {}
            for i = 1, 2 do if bits[i] ~= nil then all[#all + 1] = bits[i] end end
            all[#all + 1] = tbr
            f.format_id = mmrl.join_nonempty(all, { delim = "-" })
            formats[#formats + 1] = f
          end
          merge_subtitles(subtitles, subs)
        end
      else
        local fmt = { kind = "video", url = format_url }
        if type(file.type) == "string" then fmt.ext = mmrl.mimetype2ext(file.type, "mp4") end
        if type(file.codec) == "string" then fmt.vcodec = file.codec:lower() end
        fmt.width = mmrl.int_or_none(nn(file.width))
        fmt.height = mmrl.int_or_none(nn(file.height))
        fmt.filesize = mmrl.int_or_none(nn(file.size))
        fmt.fps = mmrl.int_or_none(nn(file.fps))
        local name = nn(file.public_name)
        if name == nil then name = nn(file.rendition) end
        fmt.format_id = mmrl.join_nonempty({ "http", name, nn(q) }, { delim = "-" })
        if fmt.filesize and duration and duration ~= 0 then
          fmt.bitrate_kbps = fmt.filesize * 8 / duration / 1024
        end
        formats[#formats + 1] = fmt
      end
    end
  end

  local texttracks = (tbl((tbl((tbl(video.metadata) or {}).connections) or {}).texttracks) or {}).total
  if math.type(texttracks) == "integer" and texttracks ~= 0 and mmrl.want_subtitles() then
    merge_subtitles(subtitles, get_subtitles(video_id, unlisted_hash))
  end

  local user = tbl(video.user) or {}
  local thumbnails
  local sizes = tbl((tbl(video.pictures) or {}).sizes)
  if sizes then
    thumbnails = {}
    for _, s in ipairs(sizes) do
      local u = tbl(s) and mmrl.url_or_none(nn(s.link))
      if u then
        thumbnails[#thumbnails + 1] = { url = s.link, width = mmrl.int_or_none(nn(s.width)), height = mmrl.int_or_none(nn(s.height)) }
      end
    end
  end
  local live = tbl(video.live) or {}
  local user_link = str(user.link)
  return {
    title = str(video.name),
    uploader = str(user.name),
    uploader_id = user_link and mmrl.url_basename(user_link) or nil,
    uploader_url = mmrl.url_or_none(user_link),
    release_timestamp = mmrl.int_or_none(nn(live.scheduled_start_time)),
    thumbnails = thumbnails,
    id = video_id,
    duration = duration,
    formats = formats,
    subtitles = subtitles,
    live_status = ({ streaming = "is_live", done = "was_live" })[str(live.status) or ""],
  }
end

local function extract_from_api(video_id, unlisted_hash)
  local video
  for _, retry in ipairs({ false, true }) do
    local r, note = call_videos_api(video_id, unlisted_hash, nil, { raw = true })
    if r.status >= 200 and r.status < 300 then
      video = mmrl.json_decode(r.body)
      break
    end
    local ok, response = pcall(mmrl.json_decode, r.body)
    response = ok and tbl(response) or {}
    local has_password = false
    for _, p in ipairs(tbl(response.invalid_parameters) or {}) do
      if tbl(p) and p.field == "password" then has_password = true end
    end
    if not retry and r.status == 400 and has_password then
      verify_video_password(video_id)
    elseif r.status == 404 and response.error_code == 5460 then
      local err = str(response.error)
      if err then err = err:match("^%s*(.-)%s*$") end
      login_required(mmrl.join_nonempty({ err,
        "Authentication may be needed due to your location.",
        "If your IP address is located in Europe you could try using a VPN/proxy,",
        "or else u" .. mmrl.login_hint():sub(2) }, { delim = " " }), video_id, "none")
    else
      mmrl.http_error(r, { note = note, video_id = video_id })
    end
  end
  if not video then
    -- A second refusal for the password, as yt-dlp's loop ends without a video.
    mmrl.fail("Unable to download the video's API JSON", video_id, { expected = false })
  end
  video = tbl(video) or {}

  local info
  local config_url = mmrl.url_or_none(nn(video.config_url))
  if config_url then
    info = parse_config(download_json(config_url, video_id), video_id)
  else
    info = parse_api_response(video, video_id, unlisted_hash)
  end

  local source = extract_original_format("https://vimeo.com/" .. video_id, video_id, unlisted_hash)
  if source then info.formats[#info.formats + 1] = source end

  info.description = nn(video.description)
  info.license = nn(video.license)
  info.release_timestamp = mmrl.parse_iso8601(nn(video.release_time))
  info.timestamp = mmrl.parse_iso8601(nn(video.created_time))
  info.view_count = mmrl.int_or_none(nn((tbl(video.stats) or {}).plays))
  local connections = tbl((tbl(video.metadata) or {}).connections) or {}
  for _, k in ipairs({ "comment", "like" }) do
    info[k .. "_count"] = mmrl.int_or_none(nn((tbl(connections[k .. "s"]) or {}).total))
  end
  return info
end

-- _get_album_data_and_hashed_pass, for a showcase video: sign in to the showcase with the
-- video password when it asks for one, which sets the cookies the video page needs.
local function album_password(album_id, video_id)
  local viewer = fetch_viewer_info(album_id)
  local album = download_json(mmrl.update_url_query("https://api.vimeo.com/albums/" .. album_id,
    { { "is_embed", "false" }, { "referrer", "" }, { "fields", "description,name,privacy" } }), album_id, nil, nil, {
    headers = { Authorization = "jwt " .. tostring(viewer.jwt), Accept = "application/json" },
  })
  if (tbl((tbl(album) or {}).privacy) or {}).view == "password" then
    local password = mmrl.video_password()
    if not truthy(password) then
      mmrl.fail("This album is protected by a password, use the --video-password option", video_id)
    end
    mmrl.report(album_id .. ": Verifying the password")
    local r = mmrl.fetch("https://vimeo.com/showcase/" .. album_id .. "/auth", {
      method = "POST",
      body = form({ { "password", password }, { "token", viewer.xsrft } }),
      headers = { ["X-Requested-With"] = "XMLHttpRequest", ["Content-Type"] = "application/x-www-form-urlencoded" },
    })
    if r.status == 401 then mmrl.fail("Wrong password", video_id) end
    if r.status < 200 or r.status >= 300 then
      mmrl.http_error(r, { note = "Unable to download JSON metadata", video_id = album_id })
    end
    local data = mmrl.json_decode(r.body)
    if not tbl(data) or data.hashed_pass == nil then
      mmrl.fail("Unable to read the showcase's password check", video_id, { expected = false })
    end
  end
end

local function is_rented(webpage, config, vod)
  if webpage:find(">You rented this title.<", 1, true) then return true end
  if truthy((tbl(config.user) or {}).purchased) then return true end
  for _, option in ipairs(tbl(vod.purchase_options) or {}) do
    if tbl(option) then
      if truthy(option.purchased) then return true end
      local label = str(option.label_string)
      if truthy(label) and (label:sub(1, 15) == "You rented this" or label:sub(-10) == " remaining") then return true end
    end
  end
  return false
end

-- JSON-LD fields that describe a file, which mmrl takes from the formats only.
local JSON_LD_FORMAT_FIELDS = { url = true, ext = true, filesize = true, tbr = true, width = true, height = true,
  vcodec = true, abr = true }

local INFO_FIELDS = { "id", "title", "description", "uploader", "uploader_id", "uploader_url", "thumbnails",
  "duration", "chapters", "subtitles", "live_status", "release_timestamp", "timestamp", "license",
  "view_count", "like_count", "comment_count", "dislike_count", "repost_count", "channel_id", "channel_url",
  "webpage_url", "tags", "artist", "average_rating", "episode", "episode_number", "season",
  "season_number", "series", "_format_sort_fields", "display_id" }

-- An info dict with yt-dlp's names as an mmrl result.
local function result_of(info)
  local out = { type = "video", media = info.formats or {} }
  for _, k in ipairs(INFO_FIELDS) do
    local v = info[k]
    if v ~= nil and v ~= mmrl.null and not JSON_LD_FORMAT_FIELDS[k] then out[k] = v end
  end
  return out
end

local function extract(page_url)
  local url, data = mmrl.unsmuggle_url(page_url, {})
  data = tbl(data) or {}
  local headers = { Referer = str(data.referer) or url }

  local m = mmrl.re_match(VALID, url)
  local video_id, unlisted_hash = m.id, nn(m.unlisted_hash)
  if unlisted_hash then return result_of(extract_from_api(video_id, unlisted_hash)) end

  if url:find("play_redirect_hls", 1, true) or url:find("moogaloop.swf", 1, true) then
    url = "https://vimeo.com/" .. video_id
  end

  local album = mmrl.re_search([[vimeo\.com/(?:album|showcase)/([0-9]+)/]], url)
  if album then album_password(album[1], video_id) end

  local parsed = mmrl.urllib.urlparse(url)
  local is_secure = parsed.scheme == "https"
  mmrl.report(video_id .. ": Downloading webpage")
  local r = mmrl.fetch(url, { headers = headers, impersonate = is_secure or nil })
  if r.status < 200 or r.status >= 300 then
    if r.status ~= 403 and r.status ~= 429 then
      mmrl.http_error(r, { note = "Unable to download webpage", video_id = video_id })
    end
    if (r.body or ""):find("Because of its privacy settings, this video cannot be played here", 1, true) then
      mmrl.fail(REFERER_HINT, video_id)
    end
    if not is_secure then
      mmrl.fail("Got HTTP Error " .. r.status .. ". " .. DCIP_MSG, video_id)
    end
    mmrl.fail("This request has been blocked due to its TLS fingerprint. Install a " ..
      "required impersonation dependency if possible, or else if you are okay with " ..
      "compromising your security/cookies, " ..
      'try replacing "https:" with "http:" in the input URL. ' .. DCIP_MSG .. ".", video_id)
  end
  local webpage = r.body
  local redirect_url = r.url

  local hostname = (parsed.netloc or ""):gsub("^.*@", ""):gsub(":%d*$", ""):lower()
  if hostname == "player.vimeo.com" then
    local config = mmrl.search_json([[\b(?:playerC|c)onfig\s*=]], webpage, "info section", { video_id = video_id })
    if tbl(config) and config.view == 4 then
      config = verify_player_video_password(redirect_url, video_id, headers)
    end
    local info = parse_config(tbl(config) or {}, video_id)
    local source = extract_original_format("https://vimeo.com/" .. video_id, video_id, nil)
    if source then info.formats[#info.formats + 1] = source end
    return result_of(info)
  end

  local vimeo_config = mmrl.search_regex([[vimeo\.config\s*=\s*(?:({.+?})|_extend\([^,]+,\s+({.+?})\));]],
    webpage, "vimeo config", { default = mmrl.null })
  if vimeo_config ~= mmrl.null and vimeo_config ~= nil then
    vimeo_config = mmrl.json_decode(vimeo_config)
    local seed_status = tbl(tbl(vimeo_config) and vimeo_config.seed_status) or {}
    if seed_status.state == "failed" then
      mmrl.fail(NAME .. " said: " .. pystr(seed_status.title), video_id)
    end
  end

  local cc_license, timestamp, description
  local info = {}
  local config_url

  local channel = mmrl.re_search([[vimeo\.com/channels/([^/?#]+)]], url)
  if channel then
    local channel_id = channel[1]
    config_url = nn(mmrl.html_search_regex([[\bdata-config-url="([^"]+)"]], webpage, "config URL", { default = mmrl.null }))
    description = mmrl.clean_html(mmrl.get_element_by_class("description", webpage))
    info.channel_id = channel_id
    info.channel_url = "https://vimeo.com/channels/" .. channel_id
  end
  if not truthy(config_url) then
    local text = mmrl.search_regex([[vimeo\.(?:clip|vod_title)_page_config\s*=\s*({.+?});]], webpage,
      "page config", { default = "{}" })
    local ok, page_config = pcall(mmrl.json_decode, text)
    if not ok then
      mmrl.warn("Failed to parse JSON " .. tostring(page_config), video_id)
      page_config = nil
    end
    if not truthy(page_config) then return result_of(extract_from_api(video_id)) end
    local player = tbl(tbl(page_config) and page_config.player)
    if not player then mmrl.fail("Unable to read the page config", video_id, { expected = false }) end
    config_url = player.config_url
    cc_license = nn(page_config.cc_license)
    local clip = tbl(page_config.clip) or {}
    timestamp = nn(clip.uploaded_on)
    local d = clip.description
    if not truthy(d) then d = page_config.description_html_escaped end
    description = mmrl.clean_html(nn(d))
  end
  local config = download_json(config_url, video_id)
  config = tbl(config) or {}
  local video = tbl(config.video) or {}
  local vod = tbl(video.vod) or {}

  if is_rented(webpage, config, vod) and truthy(vod.is_trailer) then
    local feature_id = vod.feature_id
    if truthy(feature_id) and not truthy(data.force_feature_id) then
      return {
        type = "url",
        url = mmrl.smuggle_url("https://player.vimeo.com/player/" .. pystr(feature_id), { force_feature_id = true }),
        ie = "vimeo",
      }
    end
  end

  if not truthy(description) then
    description = nn(mmrl.html_search_regex([[(?s)<div\s+class="[^"]*description[^"]*"[^>]*>(.*?)</div>]],
      webpage, "description", { default = mmrl.null }))
  end
  if not truthy(description) then
    description = nn(mmrl.html_search_meta({ "description", "og:description", "twitter:description" }, webpage,
      nil, { default = mmrl.null }))
  end
  if not truthy(description) then mmrl.warn("Cannot find video description") end

  if not truthy(timestamp) then
    timestamp = nn(mmrl.search_regex([[<time[^>]+datetime="([^"]+)"]], webpage, "timestamp", { default = mmrl.null }))
  end

  local function count(pattern, name)
    return mmrl.int_or_none(nn(mmrl.search_regex(pattern, webpage, name, { default = mmrl.null })))
  end
  local view_count = count([[UserPlays:(\d+)]], "view count")
  local like_count = count([[UserLikes:(\d+)]], "like count")
  local comment_count = count([[UserComments:(\d+)]], "comment count")

  local formats = {}
  local source = extract_original_format("https://vimeo.com/" .. video_id, video_id, nn(video.unlisted_hash))
  if source then formats[1] = source end

  local config_info = parse_config(config, video_id)
  append_all(formats, config_info.formats)
  info._format_sort_fields = config_info._format_sort_fields

  local json_ld = mmrl.search_json_ld(webpage, video_id, { default = {} })

  if not truthy(cc_license) then
    cc_license = nn(mmrl.search_regex([=[<link[^>]+rel=["']license["'][^>]+href=(["'])(?P<license>(?:(?!\1).)+)\1]=],
      webpage, "license", { default = mmrl.null, group = "license" }))
  end

  info.formats = formats
  info.timestamp = mmrl.unified_timestamp(timestamp)
  info.description = description
  info.webpage_url = url
  info.view_count = view_count
  info.like_count = like_count
  info.comment_count = comment_count
  info.license = cc_license

  local ld = {}
  for _, k in ipairs(mmrl.keys(json_ld)) do
    if not JSON_LD_FORMAT_FIELDS[k] then ld[k] = json_ld[k] end
  end
  return result_of(mmrl.merge_dicts(info, config_info, ld))
end

-- A KeyError in an extractor, as yt-dlp's extract() reports it: under the id in the URL, with no
-- extractor name.
local function key_error(key, temp_id)
  mmrl.fail((temp_id and temp_id .. ": " or "") .. "An extractor error has occurred. (caused by KeyError('" .. key .. "'))",
    nil, { expected = false, bare = true })
end

-- yt-dlp's VimeoReviewIE._real_extract.
local function extract_review(url)
  local m = mmrl.re_match(VALID, url)
  local user, video_id, review_hash = m.user, m.id, m.hash
  local data_url = "https://vimeo.com/" .. user .. "/review/data/" .. video_id .. "/" .. review_hash
  local data = download_json(data_url, video_id)
  if tbl(data) and data.isLocked == true then
    verify_video_password(video_id)
    data = download_json(data_url, video_id)
  end
  local clip_data = tbl(data) and data.clipData
  if clip_data == nil then key_error("clipData", video_id) end
  clip_data = tbl(clip_data) or {}
  local config_url = clip_data.configUrl
  if config_url == nil then key_error("configUrl", video_id) end
  local config = download_json(pystr(config_url), video_id)
  local info = parse_config(tbl(config) or {}, video_id)
  local source = extract_original_format("https://vimeo.com/" .. user .. "/review/" .. video_id .. "/" .. review_hash ..
    "/action", video_id, nn(clip_data.unlistedHash))
  if source then info.formats[#info.formats + 1] = source end
  info.description = mmrl.clean_html(nn(clip_data.description))
  return result_of(info)
end

-- yt-dlp's VHXEmbedIE._real_extract.
local function extract_vhx(page_url)
  local video_id = mmrl.re_match(VALID, page_url).id
  local url, data = mmrl.unsmuggle_url(page_url, {})
  data = tbl(data) or {}
  mmrl.report(video_id .. ": Downloading webpage")
  local webpage = mmrl.fetch(url, {
    headers = data.referer ~= nil and { Referer = str(data.referer) } or nil,
    require_ok = true, note = "Unable to download webpage", video_id = video_id,
  }).body
  local ott = mmrl.search_regex([[window\.OTTData\s*=\s*({.+})]], webpage, "ott data", { video_id = video_id })
  local ok, ott_data = pcall(mmrl.json_decode, mmrl.js_to_json(ott))
  if not ok then mmrl.fail(video_id .. ": Failed to parse JSON", nil, { expected = false }) end
  if tbl(ott_data) == nil or ott_data.config_url == nil then key_error("config_url", video_id) end
  local config = download_json(pystr(ott_data.config_url), video_id)
  local info = parse_config(tbl(config) or {}, video_id)
  info.id = video_id
  return result_of(info)
end

-- yt-dlp's _hidden_inputs, in the order the form has them.
local function hidden_inputs(html, into)
  html = mmrl.re_sub([[<!--(?:(?!<!--).)*-->]], "", html)
  for _, input_el in ipairs(mmrl.re_findall([[(?i)(<input[^>]+>)]], html)) do
    local attrs = mmrl.extract_attributes(input_el)
    if attrs.type == "hidden" or attrs.type == "submit" then
      local name = attrs.name
      if not truthy(name) then name = attrs.id end
      local value = attrs.value
      if truthy(name) and value ~= nil and value ~= mmrl.null then
        local found = false
        for _, pair in ipairs(into) do
          if pair[1] == name then
            pair[2] = value
            found = true
          end
        end
        if not found then into[#into + 1] = { name, value } end
      end
    end
  end
  return into
end

-- VimeoIE._extract_url: the first Vimeo player the page embeds, with the page as its referer.
local VIMEO_EMBEDS = {
  [=[<iframe[^>]+?src=(["'])(?P<url>(?:https?:)?//player\.vimeo\.com/video/\d+.*?)\1]=],
  [=[<embed[^>]+?src=(["'])(?P<url>(?:https?:)?//(?:www\.)?vimeo\.com/moogaloop\.swf.+?)\1]=],
  [=[<video[^>]+src=(["'])(?P<url>(?:https?:)?//(?:www\.)?vimeo\.com/[0-9]+)\1]=],
}
local function vimeo_embed(url, webpage)
  for _, re in ipairs(VIMEO_EMBEDS) do
    for m in mmrl.re_gmatch(re, webpage) do
      local embed_url = mmrl.urllib.urljoin(url, mmrl.html_unescape(m.url))
      if mmrl.re_match(VIMEO_VALID, embed_url) then return mmrl.smuggle_url(embed_url, { referer = url }) end
    end
  end
  return nil
end

-- yt-dlp's VimeoProIE._real_extract.
local function extract_pro(url)
  local m = mmrl.re_match(VALID, url)
  local display_id, video_id = m.slug, nn(m.id)
  if video_id then display_id = video_id end
  mmrl.report(display_id .. ": Downloading webpage")
  local webpage = mmrl.fetch(url, { require_ok = true, note = "Unable to download webpage", video_id = display_id }).body

  local password_form = nn(mmrl.search_regex([=[(?is)<form[^>]+?method=["']post["'][^>]*>(.+?password.+?)</form>]=],
    webpage, "password form", { default = mmrl.null }))
  if password_form then
    -- yt-dlp's errors here name the id in the URL, which a page without one lacks.
    local password = video_password(video_id)
    mmrl.report(display_id .. ": Logging in with video password")
    local r = mmrl.fetch(url, {
      method = "POST",
      body = form(hidden_inputs(password_form, { { "password", password } })),
      headers = { ["Content-Type"] = "application/x-www-form-urlencoded" },
    })
    if r.status == 418 then mmrl.fail("Wrong video password", video_id) end
    if r.status < 200 or r.status >= 300 then
      mmrl.http_error(r, { note = "Unable to download webpage", video_id = display_id })
    end
    webpage = r.body
  end

  local description
  local vimeo_url = vimeo_embed(url, webpage)
  if vimeo_url then
    description = nn(mmrl.html_search_meta("description", webpage, nil, { default = mmrl.null }))
  elseif video_id then
    vimeo_url = "https://vimeo.com/" .. video_id
  else
    mmrl.fail("No Vimeo embed or video ID could be found in VimeoPro page")
  end
  return { type = "url", url = vimeo_url, ie = "vimeo", id = video_id, transparent = true, description = description }
end

-- yt-dlp's VimeoEventIE: live events, read from Vimeo's live_events API.
local EVENT_FIELDS = { "title", "uri", "schedule", "stream_description", "stream_privacy.embed", "stream_privacy.view",
  "clip_to_play.name", "clip_to_play.uri", "clip_to_play.config_url", "clip_to_play.live.status",
  "clip_to_play.privacy.embed", "clip_to_play.privacy.view", "clip_to_play.password",
  "streamable_clip.name", "streamable_clip.uri", "streamable_clip.config_url", "streamable_clip.live.status" }
local EVENT_VIDEOS_FIELDS = { "items", "uri", "name", "config_url", "duration", "live.status" }

-- _call_events_api, returning the response so that the caller can read an error.
local function call_events_api(event_id, ep, unlisted_hash, note, fields, referrer, query, accept)
  local resource = mmrl.join_nonempty({ "event", ep, note, "API JSON" }, { delim = " " })
  local q = { { "fields", table.concat(fields, ",") } }
  if referrer ~= nil then q[#q + 1] = { "referrer", referrer } end
  for _, pair in ipairs(query) do q[#q + 1] = pair end
  local url = mmrl.join_nonempty({ "https://api.vimeo.com/live_events",
    mmrl.join_nonempty({ event_id, unlisted_hash }, { delim = ":" }), ep }, { delim = "/" })
  local jwt = fetch_viewer_info(event_id).jwt
  mmrl.report(event_id .. ": Downloading " .. resource)
  local r = mmrl.fetch(mmrl.update_url_query(url, q), {
    headers = { Accept = accept, Authorization = "jwt " .. pystr(jwt), Referer = referrer },
  })
  return r, "Failed to download " .. resource
end

local function event_json(r, note, event_id)
  if r.status < 200 or r.status >= 300 then mmrl.http_error(r, { note = note, video_id = event_id }) end
  return mmrl.json_decode(r.body)
end

-- _extract_video_id_and_unlisted_hash.
local function event_video_ids(video)
  local uri = tbl(video) and video.uri
  if type(uri) ~= "string" or uri:sub(1, 8) ~= "/videos/" then return nil, nil end
  local rest = uri:sub(9)
  local colon = rest:find(":", 1, true)
  if not colon then return rest, nil end
  local hash = rest:sub(colon + 1)
  return rest:sub(1, colon - 1), hash ~= "" and hash or nil
end

local function event_video_result(video_id, unlisted_hash, event_id)
  return {
    type = "url", ie = "vimeo", transparent = true,
    url = mmrl.join_nonempty({ "https://vimeo.com", video_id, unlisted_hash }, { delim = "/" }),
    id = video_id, display_id = event_id, live_status = "was_live",
  }
end

local function extract_event(page_url)
  local url, data = mmrl.unsmuggle_url(page_url, {})
  data = tbl(data) or {}
  local referrer = str(data.referer)
  local m = mmrl.re_match(VALID, url)
  local event_id, unlisted_hash, video_id = m.id, nn(m.unlisted_hash), nn(m.video_id)

  local live_event_data
  for _, retry in ipairs({ false, true }) do
    local r, note = call_events_api(event_id, nil, unlisted_hash, nil, EVENT_FIELDS, referrer,
      { { "clip_to_play_id", video_id or "0" } }, "application/vnd.vimeo.*+json;version=3.4.9")
    if r.status >= 200 and r.status < 300 then
      live_event_data = mmrl.json_decode(r.body)
      break
    end
    if retry or (r.status ~= 400 and r.status ~= 403) then mmrl.http_error(r, { note = note, video_id = event_id }) end
    local ok, response = pcall(mmrl.json_decode, r.body)
    response = ok and tbl(response) or {}
    local error_code = response.error_code
    if error_code == 2204 then
      verify_video_password(event_id, "event")
    elseif error_code == 3200 then
      mmrl.fail(REFERER_HINT, event_id)
    elseif truthy(response.error) then
      mmrl.fail("Vimeo says: " .. pystr(response.error), event_id)
    else
      mmrl.http_error(r, { note = note, video_id = event_id })
    end
  end

  local privacy = tbl(live_event_data) and live_event_data.stream_privacy
  if privacy == nil then key_error("stream_privacy", event_id) end
  local view_policy = tbl(privacy) and privacy.view
  if view_policy == nil then key_error("view", event_id) end
  if view_policy == "nobody" then mmrl.fail("This event has not been made available to anyone", event_id) end

  local clip_data = tbl(live_event_data.clip_to_play) or {}
  local clip_status = tbl(clip_data.live) and str(clip_data.live.status)
  local start_time = tbl(live_event_data.schedule) and str(live_event_data.schedule.start_time)
  local release_timestamp = start_time and mmrl.parse_iso8601(start_time)

  local live_status, config_url
  if clip_status == "unavailable" and release_timestamp and release_timestamp > mmrl.time() then
    -- yt-dlp's raise_no_formats names no video in its warning, but its error gets the event's id.
    if mmrl.ignore_no_formats_error() then
      mmrl.raise_no_formats("This live event is scheduled for " .. start_time)
    else
      mmrl.fail("This live event is scheduled for " .. start_time, event_id)
    end
    live_status = "is_upcoming"
  elseif view_policy == "embed_only" then
    mmrl.report(event_id .. ": Downloading embed iframe webpage")
    local page = mmrl.fetch(mmrl.join_nonempty({ "https://vimeo.com/event", event_id, "embed", unlisted_hash }, { delim = "/" }), {
      headers = referrer and { Referer = referrer } or nil, impersonate = true,
      require_ok = true, note = "Unable to download webpage", video_id = event_id,
    })
    live_status = "was_live"
    config_url = mmrl.html_search_regex([[\bdata-config-url="([^"]+)"]], page.body, "config URL", { video_id = event_id })
  else
    local video_filter
    if video_id then
      local clip_id, clip_hash = event_video_ids(clip_data)
      if video_id == clip_id and clip_status == "done" and (clip_hash or view_policy ~= "unlisted") then
        return event_video_result(clip_id, clip_hash, event_id)
      end
      video_filter = function(v) return (event_video_ids(v)) == video_id end
    else
      video_filter = function(v)
        local live = tbl(v) and tbl(v.live)
        return not (live and live.status == "unavailable")
      end
    end

    local video
    local page = 1
    while true do
      local r, note = call_events_api(event_id, "videos", unlisted_hash, "page " .. page, EVENT_VIDEOS_FIELDS, referrer,
        { { "page", tostring(page) } }, "application/vnd.vimeo.*;version=3.4.1")
      local videos_data = tbl(event_json(r, note, event_id)) or {}
      for _, v in ipairs(tbl(videos_data.data) or {}) do
        if video_filter(v) then
          video = v
          break
        end
      end
      local paging = tbl(videos_data.paging)
      if video or not (paging and str(paging.next)) then break end
      page = page + 1
    end
    if not video then mmrl.fail("This event video is unavailable", event_id) end

    local status = tbl(video) and tbl(video.live) and str(video.live.status)
    if status == "streaming" then
      live_status = "is_live"
    elseif status == "done" or status == nil then
      live_status = "was_live"
    end
    if live_status == "was_live" then
      local vid, vhash = event_video_ids(video)
      return event_video_result(vid, vhash, event_id)
    end
    if tbl(video) == nil or video.config_url == nil then key_error("config_url", event_id) end
    config_url = pystr(video.config_url)
  end

  local info
  if truthy(config_url) then
    info = parse_config(tbl(download_json(config_url, event_id, "Downloading config JSON")) or {}, event_id)
  else
    info = { id = event_id }
  end
  if info.live_status == "post_live" then
    mmrl.warn("This live event recently ended and some formats may not yet be available")
  end

  local out = {
    title = str(live_event_data.title), description = str(live_event_data.stream_description),
    display_id = event_id, live_status = live_status, release_timestamp = release_timestamp,
  }
  for k, v in pairs(info) do
    if v ~= nil and v ~= mmrl.null then out[k] = v end
  end
  return result_of(out)
end

local EXTRACT = {
  ["vimeo:event"] = extract_event,
  ["vimeo:review"] = extract_review,
  ["vhx:embed"] = extract_vhx,
  ["vimeo:pro"] = extract_pro,
}

return {
  name = NAME,
  key = VARIANT and VARIANTS[VARIANT].key or "Vimeo",
  hosts = VARIANT and VARIANTS[VARIANT].hosts or { "vimeo.com", "www.vimeo.com", "player.vimeo.com" },
  urls = { VALID },
  variants = (not VARIANT) and VARIANT_NAMES or nil,
  netrc_machine = "vimeo",
  login = login,
  initialize = initialize,
  extract = EXTRACT[VARIANT] or extract,
}
