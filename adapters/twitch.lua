-- Twitch past broadcasts (twitch.tv/videos/<id>), clips (clips.twitch.tv/<slug>,
-- twitch.tv/<channel>/clip/<slug>) and live channels (twitch.tv/<channel>), as yt-dlp's
-- TwitchVodIE, TwitchClipsIE and TwitchStreamIE read them: the video's details from Twitch's
-- GraphQL API, an access token for its HLS playlist on usher.ttvnw.net, and for a past
-- broadcast its chapters and storyboard (seek preview images, downloaded as one MHTML file).
--
-- This file makes the past broadcast adapter. MMRL runs it again for the clip, collection,
-- channel list and live channel adapters, which share its sign-in and its GraphQL calls.
-- The list pages are yt-dlp's TwitchCollectionIE, TwitchVideosIE, TwitchVideosClipsIE and
-- TwitchVideosCollectionsIE.
--
-- Not yet here: yt-dlp's --live-from-start for a channel that is live.
local VARIANT = ...
local NAME = VARIANT or "twitch:vod"

local TWITCH_HOSTS = { "twitch.tv", "www.twitch.tv", "go.twitch.tv", "m.twitch.tv" }
local function hosts_with(...)
  local out = {}
  for _, h in ipairs(TWITCH_HOSTS) do out[#out + 1] = h end
  for _, h in ipairs({ ... }) do out[#out + 1] = h end
  return out
end

local VARIANTS = {
  ["twitch:clips"] = { key = "TwitchClips", hosts = hosts_with("clips.twitch.tv"),
    -- yt-dlp's TwitchClipsIE._VALID_URL.
    valid = [[(?x)
                    https?://
                        (?:
                            clips\.twitch\.tv/(?:embed\?.*?\bclip=|(?:[^/]+/)*)|
                            (?:(?:www|go|m)\.)?twitch\.tv/(?:[^/]+/)?clip/
                        )
                        (?P<id>[^/?#&]+)
                    ]] },
  ["twitch:collection"] = { key = "TwitchCollection", hosts = hosts_with(),
    valid = [[https?://(?:(?:www|go|m)\.)?twitch\.tv/collections/(?P<id>[^/]+)]] },
  -- The two list pages that a channel's videos page can show with ?filter=, ahead of it, as
  -- yt-dlp's TwitchVideosIE.suitable() leaves them to their own extractors.
  ["twitch:videos:clips"] = { key = "TwitchVideosClips", hosts = hosts_with(),
    valid = [[https?://(?:(?:www|go|m)\.)?twitch\.tv/(?P<id>[^/]+)/(?:clips|videos/*?\?.*?\bfilter=clips)]] },
  ["twitch:videos:collections"] = { key = "TwitchVideosCollections", hosts = hosts_with(),
    valid = [[https?://(?:(?:www|go|m)\.)?twitch\.tv/(?P<id>[^/]+)/videos/*?\?.*?\bfilter=collections]] },
  ["twitch:videos"] = { key = "TwitchVideos", hosts = hosts_with(),
    valid = [[https?://(?:(?:www|go|m)\.)?twitch\.tv/(?P<id>[^/]+)/(?:videos|profile)]] },
  ["twitch:stream"] = { key = "TwitchStream", hosts = hosts_with("player.twitch.tv"),
    -- yt-dlp's TwitchStreamIE._VALID_URL. Its suitable() leaves past broadcasts, clips, collections
    -- and the channel list pages to their own extractors: the adapters ahead of this one match them
    -- first, and the lookahead keeps a list page's address from being taken for a channel.
    valid = [[(?x)
                    https?://
                        (?:
                            (?:(?:www|go|m)\.)?twitch\.tv/(?!collections/[^/]+|[^/]+/(?:videos|profile|clips))|
                            player\.twitch\.tv/\?.*?\bchannel=
                        )
                        (?P<id>[^/#?]+)
                    ]] },
}
local VARIANT_NAMES = {
  "twitch:clips", "twitch:collection", "twitch:videos:clips", "twitch:videos:collections", "twitch:videos",
  "twitch:stream",
}

-- yt-dlp's TwitchVodIE._VALID_URL.
local VALID = [[(?x)
                    https?://
                        (?:
                            (?:(?:www|go|m)\.)?twitch\.tv/(?:[^/]+/v(?:ideo)?|videos)/|
                            player\.twitch\.tv/\?.*?\bvideo=v?|
                            www\.twitch\.tv/[^/]+/schedule\?vodID=
                        )
                        (?P<id>\d+)
                    ]]
if VARIANT then VALID = VARIANTS[VARIANT].valid end

local USHER_BASE = "https://usher.ttvnw.net"
local LOGIN_FORM_URL = "https://www.twitch.tv/login"
local LOGIN_POST_URL = "https://passport.twitch.tv/login"
local GQL_URL = "https://gql.twitch.tv/gql"

local OPERATION_HASHES = {
  CollectionSideBar = "016e1e4ccee0eb4698eb3bf1a04dc1c077fb746c78c82bac9a8f0289658fbd1a",
  FilterableVideoTower_Videos = "67004f7881e65c297936f32c75246470629557a393788fb5a69d6d9a25a8fd5f",
  ClipsCards__User = "1cd671bfa12cec480499c087319f26d21925e9695d1f80225aae6a4354f23088",
  ChannelCollectionsContent = "5247910a19b1cd2b760939bf4cba4dcbd3d13bdf8c266decd16956f6ef814077",
  ShareClipRenderStatus = "2db6a3b20eabf510bd3cf465ae2408834b59eb6b8af89ca73ab1486cacecfb63",
  StreamMetadata = "ad022ca32220d5523d03a23cbcb5beaa1e0999889c1f8f78f9f2520dafb5cae6",
  ComscoreStreamingQuery = "e1edae8122517d013405f237ffcc124515dc6ded82480a88daef69c83b53ac01",
  VideoPreviewOverlay = "9515480dee68a77e667cb19de634739d33f243572b007e98e67184b1a5d8369f",
  VideoMetadata = "45111672eea2e507f8ba44d101a61862f9c56b11dee09a15634cb75cb9b9084d",
  VideoPlayer_ChapterSelectButtonVideo = "71835d5ef425e154bf282453a926d99b328cdc5e32f36d3a209d0f4778b41203",
  VideoPlayer_VODSeekbarPreviewVideo = "07e99e4d56c5a7c67117a154777b0baf85a5ffefa393b213f4bc712ccaf85dd6",
}

local function tbl(v)
  if type(v) == "table" and v ~= mmrl.null then return v end
  return nil
end

local function str(v)
  if type(v) == "string" then return v end
  return nil
end

-- Python's truth value, for the values JSON gives.
local function truthy(v)
  if v == nil or v == mmrl.null or v == false or v == "" or v == 0 then return false end
  if type(v) == "table" then return next(v) ~= nil end
  return true
end

local function nn(v)
  if v == mmrl.null then return nil end
  return v
end

-- A JSON object that json_encode writes in the order of the pairs given.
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

local function client_id()
  return mmrl.configuration_arg("client_id", { "ue6666qo983tsx6so1t0vnawi233wa" },
    { ie_key = "twitch", casesense = true })[1]
end

local function auth_token()
  return mmrl.get_cookies("https://gql.twitch.tv")["auth-token"]
end

-- _download_json: the note shown, a fetch that must succeed, and the JSON it gives.
local function report(video_id, note)
  if video_id then mmrl.report(video_id .. ": " .. note) else mmrl.report(note) end
end

-- _download_base_gql: one POST of the operations as JSON.
local function download_base_gql(video_id, ops, note)
  local headers = { ["Content-Type"] = "text/plain;charset=UTF-8", ["Client-ID"] = client_id() }
  local token = auth_token()
  if truthy(token) then headers.Authorization = "OAuth " .. token end
  report(video_id, note)
  local r = mmrl.fetch(GQL_URL, {
    method = "POST", body = mmrl.json_encode(ops), headers = headers,
    require_ok = true, note = "Unable to download JSON metadata", video_id = video_id,
  })
  return mmrl.json_decode(r.body)
end

-- _download_gql: named operations, each with the hash of its persisted query.
local function download_gql(video_id, ops, note)
  local list = {}
  for _, op in ipairs(ops) do
    list[#list + 1] = obj({
      { "operationName", op[1] },
      { "variables", obj(op[2]) },
      { "extensions", obj({ { "persistedQuery", obj({ { "version", 1 }, { "sha256Hash", OPERATION_HASHES[op[1]] } }) } }) },
    })
  end
  return download_base_gql(video_id, list, note)
end

-- A KeyError in an extractor, as yt-dlp's extract() reports it: under the id in the URL, with no
-- extractor name.
local function key_error(key, video_id)
  mmrl.fail((video_id and video_id .. ": " or "") .. "An extractor error has occurred. (caused by KeyError('" .. key .. "'))",
    nil, { expected = false, bare = true })
end

-- _download_access_token: the value and signature that the HLS playlist asks for.
local function download_access_token(video_id, token_kind, param_name)
  local method = token_kind .. "PlaybackAccessToken"
  local query = string.format([[{
              %s(
                %s: "%s",
                params: {
                  platform: "web",
                  playerBackend: "mediaplayer",
                  playerType: "site"
                }
              )
              {
                value
                signature
              }
            }]], method, param_name, video_id)
  local data = download_base_gql(video_id, obj({ { "query", query } }),
    "Downloading " .. token_kind .. " access token GraphQL")
  local d = tbl(data) and tbl(data.data)
  if not d then key_error("data", video_id) end
  local token = tbl(d[method])
  if not token then key_error(method, video_id) end
  return token
end

-- _get_thumbnails: the full-size picture, then the one Twitch gave.
local function get_thumbnails(thumbnail)
  if not truthy(thumbnail) then return nil end
  return {
    obj({ { "url", mmrl.re_sub([[\d+x\d+(\.\w+)($|(?=[?#]))]], [[0x0\g<1>]], thumbnail) }, { "preference", 1 } }),
    { url = thumbnail },
  }
end

-- _extract_twitch_m3u8_formats: the HLS playlist for the access token. A 403 that Twitch
-- explains in JSON ends discovery with its reason.
local function twitch_m3u8_formats(path, video_id, token, signature, error_id, live_from_start)
  local url = mmrl.update_url_query(USHER_BASE .. "/" .. path .. "/" .. video_id .. ".m3u8", {
    { "allow_source", "true" },
    { "allow_audio_only", "true" },
    { "allow_spectre", "true" },
    { "p", math.random(1000000, 10000000) },
    { "platform", "web" },
    { "player", "twitchweb" },
    { "supported_codecs", "av1,h265,h264" },
    { "playlist_include_framerate", "true" },
    { "sig", signature },
    { "token", token },
  })
  report(video_id, "Downloading m3u8 information")
  local r = mmrl.fetch(url)
  if r.status < 200 or r.status > 299 then
    if r.status == 403 and r.headers["content-type"] == "application/json" then
      local ok, decoded = pcall(mmrl.json_decode, r.body)
      local info = {}
      if ok and tbl(decoded) and tbl(decoded[1]) and decoded[1][1] == nil then info = decoded[1] end
      local code = nn(info.error_code)
      if code == "vod_manifest_restricted" or code == "unauthorized_entitlements" then
        local common = "access to this subscriber-only content"
        if truthy(auth_token()) then mmrl.fail("Your account does not have " .. common, error_id) end
        mmrl.fail("You must be logged into an account that has " .. common .. ". " .. mmrl.login_hint(), error_id)
      end
      local msg = mmrl.join_nonempty({ code, nn(info.error) }, { delim = ": " })
      if msg ~= "" then mmrl.fail(msg, error_id) end
    end
    return mmrl.http_error(r, { note = "Failed to download m3u8 information", video_id = video_id })
  end
  local formats = mmrl.m3u8_formats(r.body, r.url, { ext = "mp4" }) or {}
  for _, f in ipairs(formats) do
    -- yt-dlp has ffmpeg write AV1 into MP4, since MPEG-TS does not carry it well yet.
    if type(f.vcodec) == "string" and f.vcodec:sub(1, 4) == "av01" then f.ffmpeg_args_out = { "-f", "mp4" } end
    -- --live-from-start: ffmpeg reads the playlist from its first segment.
    if live_from_start then
      f.ffmpeg_args = { "-live_start_index", "0" }
      f.is_from_start = true
    end
  end
  return formats
end

-- _prefer_source: the format Twitch calls the source is the best.
local function prefer_source(formats)
  for _, f in ipairs(formats) do
    if f.format_id == "Source" then
      f.quality = 10
      return
    end
  end
  for _, f in ipairs(formats) do
    if type(f.url) == "string" and f.url:find("/chunked/", 1, true) then
      f.quality = 10
      f.format_note = "Source"
    end
  end
end

-- _perform_login: Twitch's sign-in form, posted as JSON, and its two-factor step.
local function login(username, password, url)
  local error_id = temp_id(url)
  local function fail(message)
    mmrl.fail("Unable to login. Twitch said: " .. mmrl.str_or_none(message), error_id)
  end

  local function login_step(page, page_url, note, data)
    local form = {}
    local html = mmrl.re_sub([[<!--(?:(?!<!--).)*-->]], "", page)
    local function set(name, value)
      for _, pair in ipairs(form) do
        if pair[1] == name then
          pair[2] = value
          return
        end
      end
      form[#form + 1] = { name, value }
    end
    for _, input_el in ipairs(mmrl.re_findall([[(?i)(<input[^>]+>)]], html)) do
      local attrs = mmrl.extract_attributes(input_el)
      if attrs.type == "hidden" or attrs.type == "submit" then
        local name = attrs.name
        if not truthy(name) then name = attrs.id end
        local value = attrs.value
        if truthy(name) and value ~= nil and value ~= mmrl.null then set(name, value) end
      end
    end
    for _, pair in ipairs(data) do set(pair[1], pair[2]) end

    local post_url = mmrl.search_regex([[<form[^>]+action=(["'])(?P<url>.+?)\1]], page, "post url",
      { default = LOGIN_POST_URL, group = "url" })
    post_url = mmrl.urljoin(page_url, post_url)

    local headers = {
      Referer = page_url,
      Origin = "https://www.twitch.tv",
      ["Content-Type"] = "text/plain;charset=UTF-8",
    }
    report(nil, note)
    local r = mmrl.fetch(post_url, {
      method = "POST", body = mmrl.json_encode(obj(form)), headers = headers,
      require_ok = true, expected_status = 400, note = "Unable to download JSON metadata", video_id = error_id,
    })
    local response = tbl(mmrl.json_decode(r.body)) or {}
    for _, key in ipairs({ "error", "error_description", "error_code" }) do
      if truthy(response[key]) then fail(response[key]) end
    end
    if (str(response.message) or ""):find("Authenticated successfully", 1, true) then return nil end

    local redirect = response.redirect
    if not truthy(redirect) then
      redirect = response.redirect_path
      if redirect == nil then key_error("redirect_path", error_id) end
    end
    local redirect_url = mmrl.urljoin(post_url, nn(redirect))
    report(nil, "Downloading login redirect page")
    local page2 = mmrl.fetch(redirect_url, {
      headers = headers, require_ok = true, note = "Unable to download webpage", video_id = error_id,
    })
    return page2.body, page2.url
  end

  report(nil, "Downloading login page")
  local r = mmrl.fetch(LOGIN_FORM_URL, { require_ok = true, note = "Unable to download webpage", video_id = error_id })
  local login_page = r.body
  -- Some Tor nodes and public proxies are blocked completely.
  if login_page:find("blacklist_message", 1, true) then fail(mmrl.clean_html(login_page)) end

  local redirect_page, redirect_url = login_step(login_page, r.url, "Logging in", {
    { "username", username }, { "password", password or "" }, { "client_id", client_id() },
  })
  if not redirect_page then return end

  if mmrl.re_search([[(?i)<form[^>]+id="two-factor-submit"]], redirect_page) then
    local tfa_token = mmrl.twofactor("two-factor authentication token")
    login_step(redirect_page, redirect_url, "Submitting TFA token", {
      { "authy_token", tfa_token }, { "remember_2fa", "true" },
    })
  end
end

-- TwitchVodIE ---------------------------------------------------------------------------------

-- _download_info: the video from the first operation that has one, with every chapter
-- ("moment") and the first storyboard URL among the three.
local function download_info(item_id)
  local data = download_gql(item_id, {
    { "VideoMetadata", { { "channelLogin", "" }, { "videoID", item_id } } },
    { "VideoPlayer_ChapterSelectButtonVideo", { { "includePrivate", false }, { "videoID", item_id } } },
    { "VideoPlayer_VODSeekbarPreviewVideo", { { "includePrivate", false }, { "videoID", item_id } } },
  }, "Downloading stream metadata GraphQL")

  local items = {}
  if tbl(data) then
    for _, k in ipairs(mmrl.keys(data)) do items[#items + 1] = data[k] end
  end
  local function video_of(item)
    local d = tbl(item) and tbl(item.data)
    return d and nn(d.video)
  end

  local video
  for _, item in ipairs(items) do
    video = video_of(item)
    if video ~= nil then break end
  end
  if video == nil then mmrl.fail("Video " .. item_id .. " does not exist", item_id) end
  video = tbl(video) or {}

  local moments, storyboard = {}, nil
  for _, item in ipairs(items) do
    local v = tbl(video_of(item))
    if v then
      local m = tbl(v.moments)
      local edges = m and tbl(m.edges)
      if edges then
        for _, k in ipairs(mmrl.keys(edges)) do
          local node = tbl(edges[k]) and nn(edges[k].node)
          if node ~= nil then moments[#moments + 1] = node end
        end
      end
      if storyboard == nil then storyboard = mmrl.url_or_none(v.seekPreviewsURL) end
    end
  end
  return video, moments, storyboard
end

-- _extract_chapters: the moments Twitch marks, or else one chapter for the game played.
local function extract_chapters(info, moments, item_id)
  local chapters = {}
  if #moments == 0 then
    local game = tbl(info.game) and nn(info.game.displayName)
    if truthy(game) then chapters[1] = obj({ { "title", mmrl.str_or_none(game) }, { "start_time", 0 } }) end
    return chapters
  end
  for _, moment in ipairs(moments) do
    moment = tbl(moment) or {}
    local start_time = mmrl.int_or_none(nn(moment.positionMilliseconds), 1000)
    local duration = mmrl.int_or_none(nn(moment.durationMilliseconds), 1000)
    local name = mmrl.str_or_none(nn(moment.description))
    if start_time == nil or duration == nil then
      mmrl.warn("Important chapter information missing for chapter " .. (name or "None"), item_id)
    else
      chapters[#chapters + 1] = { start_time = start_time, end_time = start_time + duration, title = name }
    end
  end
  return chapters
end

local function extract_info_gql(info, moments, item_id)
  local vod_id = info.id
  if not truthy(vod_id) then vod_id = item_id end
  vod_id = mmrl.str_or_none(vod_id)
  -- The id keeps its "v", as older download archives have it.
  if vod_id:sub(1, 1) ~= "v" then vod_id = "v" .. vod_id end
  local thumbnail = mmrl.url_or_none(info.previewThumbnailURL)
  local is_live
  if thumbnail then
    if mmrl.re_search([[/404_processing_[^.?#]+\.png]], thumbnail) then
      is_live = info.broadcastType == "ARCHIVE"
      thumbnail = nil
    else
      is_live = false
    end
  end
  local owner = tbl(info.owner) or {}
  local title = info.title
  if not truthy(title) then title = "Untitled Broadcast" end
  return {
    id = vod_id,
    title = mmrl.str_or_none(title),
    description = str(info.description),
    duration = mmrl.int_or_none(nn(info.lengthSeconds)),
    thumbnails = get_thumbnails(thumbnail),
    uploader = str(owner.displayName),
    uploader_id = str(owner.login),
    timestamp = mmrl.unified_timestamp(str(info.publishedAt)),
    view_count = mmrl.int_or_none(nn(info.viewCount)),
    chapters = extract_chapters(info, moments, item_id),
    is_live = is_live,
    was_live = true,
  }
end

-- _extract_storyboard: the seek preview images, widest first, as storyboard formats.
local function extract_storyboard(item_id, storyboard_json_url, duration)
  local out = {}
  if not truthy(duration) or not storyboard_json_url then return out end
  report(item_id, "Downloading storyboard metadata JSON")
  local r = mmrl.fetch(storyboard_json_url, { fatal = false, note = "Unable to download JSON metadata", video_id = item_id })
  local spec = r and tbl(mmrl.json_decode(r.body)) or {}
  local list = {}
  for i, k in ipairs(mmrl.keys(spec)) do list[#list + 1] = { s = tbl(spec[k]) or {}, i = i } end
  -- Python's sort keeps the order of equal widths.
  table.sort(list, function(a, b)
    local wa, wb = mmrl.int_or_none(nn(a.s.width)) or 0, mmrl.int_or_none(nn(b.s.width)) or 0
    if wa ~= wb then return wa > wb end
    return a.i < b.i
  end)
  local base = mmrl.base_url(storyboard_json_url)
  for i, entry in ipairs(list) do
    local s = entry.s
    local count = mmrl.int_or_none(nn(s.count))
    local images = tbl(s.images)
    if truthy(images) and truthy(count) then
      local fragment_duration = duration / #images
      local fragments = {}
      for _, path in ipairs(images) do
        fragments[#fragments + 1] = { url = mmrl.urljoin(base, path), duration = fragment_duration }
      end
      out[#out + 1] = {
        kind = "image",
        format_id = "sb" .. (i - 1),
        format_note = "storyboard",
        ext = "mhtml",
        protocol = "mhtml",
        acodec = "none",
        vcodec = "none",
        url = mmrl.urljoin(base, images[1]),
        width = mmrl.int_or_none(nn(s.width)),
        height = mmrl.int_or_none(nn(s.height)),
        fps = count / duration,
        rows = mmrl.int_or_none(nn(s.rows)),
        columns = mmrl.int_or_none(nn(s.cols)),
        fragments = fragments,
      }
    end
  end
  return out
end

local function extract_vod(url)
  local vod_id = mmrl.re_match(VALID, url).id
  local video, moments, storyboard = download_info(vod_id)
  local info = extract_info_gql(video, moments, vod_id)
  local access_token = download_access_token(vod_id, "video", "id")

  local formats = twitch_m3u8_formats("vod", vod_id, nn(access_token.value), nn(access_token.signature), vod_id,
    mmrl.live_from_start())
  for _, f in ipairs(extract_storyboard(vod_id, storyboard, info.duration)) do formats[#formats + 1] = f end
  prefer_source(formats)
  info.media = formats

  local query = mmrl.urllib.parse_qs(mmrl.urllib.urlparse(url).query)
  if query.t then info.start_time = mmrl.parse_duration(query.t[1]) end
  return info
end

-- TwitchStreamIE ------------------------------------------------------------------------------

-- The page reader of the channel lists, defined with them below.
local list_page

-- TwitchStreamIE._extract_entry: the channel's newest video, with the time it was published.
local STREAM_VOD_LIST = {
  operation = "FilterableVideoTower_Videos", entry_kind = "video", edge_kind = "VideoEdge", node_kind = "Video",
  page_limit = 1,
  entry = function(node)
    local video_id = nn(node.id)
    if not truthy(video_id) then return nil end
    return {
      type = "url", ie = "twitch:vod",
      id = "v" .. mmrl.str_or_none(video_id),
      url = "https://www.twitch.tv/videos/" .. mmrl.str_or_none(video_id),
      title = nn(node.title),
      timestamp = mmrl.unified_timestamp(str(node.publishedAt)) or 0,
    }
  end,
}

local function extract_stream(url)
  local error_id = temp_id(url)
  local channel_name = error_id:lower()

  local gql = download_gql(channel_name, {
    { "StreamMetadata", { { "channelLogin", channel_name }, { "includeIsDJ", true } } },
    { "ComscoreStreamingQuery", { { "channel", channel_name }, { "clipSlug", "" }, { "isClip", false },
      { "isLive", true }, { "isVodOrCollection", false }, { "vodID", "" } } },
    { "VideoPreviewOverlay", { { "login", channel_name } } },
  }, "Downloading stream GraphQL")

  local function user_of(i)
    local item = tbl(gql) and tbl(gql[i])
    local d = item and tbl(item.data)
    return d and nn(d.user)
  end
  local user = user_of(1)
  if not truthy(user) then mmrl.fail(channel_name .. " does not exist", error_id) end
  user = tbl(user) or {}
  local stream = nn(user.stream)
  if not truthy(stream) then mmrl.fail("The channel is not currently live", channel_name) end
  stream = tbl(stream) or {}

  local timestamp = mmrl.unified_timestamp(str(stream.createdAt))

  -- --live-from-start: the channel's newest video, when it began with this stream, holds the stream
  -- from its start.
  if mmrl.live_from_start() then
    mmrl.report(channel_name .. ": Extracting VOD to download live from start")
    local page = list_page(STREAM_VOD_LIST, {
      channel = channel_name, page = 1, cursor = mmrl.null, error_id = error_id,
      variables = obj({ { "channelOwnerLogin", channel_name }, { "broadcastType", mmrl.null }, { "videoSort", "TIME" } }),
    })
    local entry = page.entries[1]
    if entry then
      local published = entry.timestamp
      entry.timestamp = nil
      if published >= ((timestamp and timestamp ~= 0) and timestamp or math.huge) then return entry end
    end
    mmrl.warn("Unable to extract the VOD associated with this livestream", channel_name)
  end

  local access_token = download_access_token(channel_name, "stream", "channelName")

  local stream_id = stream.id
  if not truthy(stream_id) then stream_id = channel_name end
  local formats = twitch_m3u8_formats("api/channel/hls", channel_name, nn(access_token.value),
    nn(access_token.signature), error_id)
  prefer_source(formats)

  local sq_user = tbl(user_of(2)) or {}
  local uploader = nn(sq_user.displayName)
  local settings = tbl(sq_user.broadcastSettings)
  local description = settings and str(settings.title)
  local overlay = tbl(user_of(3))
  local thumbnail = overlay and tbl(overlay.stream) and mmrl.url_or_none(str(overlay.stream.previewImageURL))

  local title = truthy(uploader) and mmrl.str_or_none(uploader) or channel_name
  local stream_type = nn(stream.type)
  if stream_type == "rerun" or stream_type == "live" then title = title .. " (" .. stream_type .. ")" end

  local view_count = stream.viewers
  if type(view_count) ~= "number" then view_count = nil end

  return {
    id = mmrl.str_or_none(stream_id),
    display_id = channel_name,
    title = title,
    description = description,
    thumbnails = get_thumbnails(thumbnail),
    uploader = str(uploader),
    uploader_id = channel_name,
    timestamp = timestamp,
    view_count = view_count,
    media = formats,
    is_live = stream_type == "live",
  }
end

-- TwitchClipsIE -------------------------------------------------------------------------------

local function extract_clip(url)
  local slug = temp_id(url)
  local data = download_gql(slug, { { "ShareClipRenderStatus", { { "slug", slug } } } }, "Downloading clip GraphQL")
  local first = tbl(data) and tbl(data[1])
  local d = first and tbl(first.data)
  local clip = d and nn(d.clip)
  if not truthy(clip) then mmrl.fail("This clip is no longer available", slug) end
  clip = tbl(clip) or {}

  local pat = tbl(clip.playbackAccessToken)
  if not pat then key_error("playbackAccessToken", slug) end
  local access_query = { { "sig", nn(pat.signature) }, { "token", nn(pat.value) } }
  local assets = tbl(clip.assets) or {}
  local asset_default = tbl(assets[1]) or {}
  local asset_portrait = tbl(assets[2]) or {}

  local function qualities_of(asset)
    local list = {}
    local vq = tbl(asset.videoQualities)
    if vq then
      for _, k in ipairs(mmrl.keys(vq)) do
        local v = tbl(vq[k])
        if v and mmrl.url_or_none(v.sourceURL) then list[#list + 1] = v end
      end
    end
    return list
  end

  local formats = {}
  local default_aspect_ratio = mmrl.float_or_none(nn(asset_default.aspectRatio))
  for _, v in ipairs(qualities_of(asset_default)) do
    formats[#formats + 1] = {
      kind = "video",
      url = mmrl.update_url_query(v.sourceURL, access_query),
      format_id = str(v.quality),
      height = mmrl.int_or_none(nn(v.quality)),
      fps = mmrl.float_or_none(nn(v.frameRate)),
      aspect_ratio = default_aspect_ratio,
    }
  end
  local portrait_aspect_ratio = mmrl.float_or_none(nn(asset_portrait.aspectRatio))
  for _, v in ipairs(qualities_of(asset_portrait)) do
    formats[#formats + 1] = {
      kind = "video",
      url = mmrl.update_url_query(v.sourceURL, access_query),
      format_id = mmrl.join_nonempty({ "portrait", nn(v.quality) }),
      height = mmrl.int_or_none(nn(v.quality)),
      fps = mmrl.float_or_none(nn(v.frameRate)),
      aspect_ratio = portrait_aspect_ratio,
      quality = -2,
    }
  end

  local thumbnails = {}
  local thumb_asset_default_url = mmrl.url_or_none(asset_default.thumbnailURL)
  if thumb_asset_default_url then
    thumbnails[#thumbnails + 1] = obj({ { "id", "default" }, { "url", thumb_asset_default_url }, { "preference", 0 } })
  end
  local thumb_asset_portrait_url = mmrl.url_or_none(asset_portrait.thumbnailURL)
  if thumb_asset_portrait_url then
    thumbnails[#thumbnails + 1] = obj({ { "id", "portrait" }, { "url", thumb_asset_portrait_url }, { "preference", -1 } })
  end
  local thumb_default_url = mmrl.url_or_none(clip.thumbnailURL)
  if thumb_default_url and thumb_default_url ~= thumb_asset_default_url then
    thumbnails[#thumbnails + 1] = obj({ { "id", "small" }, { "url", thumb_default_url }, { "preference", -2 } })
  end

  if #formats == 0 then
    mmrl.fail("An extractor error has occurred. (caused by IndexError('list index out of range'))", slug,
      { expected = false })
  end
  local old_id = mmrl.search_regex([[%7C(\d+)(?:-\d+)?.mp4]], formats[#formats].url, "old id", { default = mmrl.null })

  local broadcaster = tbl(clip.broadcaster) or {}
  local curator = tbl(clip.curator) or {}
  local game = tbl(clip.game) or {}
  local followers = tbl(broadcaster.followers) or {}
  local id = clip.id
  if not truthy(id) then id = slug end
  local channel = str(broadcaster.displayName)
  local category = str(game.displayName)
  local verified = broadcaster.isPartner
  if type(verified) ~= "boolean" then verified = nil end

  return {
    id = mmrl.str_or_none(id),
    _old_archive_ids = old_id and old_id ~= mmrl.null and { "twitchclips " .. old_id } or nil,
    display_id = slug,
    media = formats,
    thumbnails = thumbnails,
    title = str(clip.title),
    duration = mmrl.int_or_none(nn(clip.durationSeconds)),
    view_count = mmrl.int_or_none(nn(clip.viewCount)),
    timestamp = mmrl.parse_iso8601(str(clip.createdAt)),
    creators = truthy(channel) and { channel } or nil,
    channel = channel,
    channel_id = str(broadcaster.id),
    channel_follower_count = mmrl.int_or_none(nn(followers.totalCount)),
    channel_is_verified = verified,
    uploader = str(curator.displayName),
    uploader_id = str(curator.id),
    categories = truthy(category) and { category } or nil,
  }
end

-- The list pages ------------------------------------------------------------------------------

-- _make_video_result: a past broadcast in a list, handed to the past broadcast adapter.
local function video_entry(node)
  local video_id = nn(node.id)
  if not truthy(video_id) then return nil end
  return {
    type = "url", transparent = true, ie = "twitch:vod",
    id = "v" .. mmrl.str_or_none(video_id),
    url = "https://www.twitch.tv/videos/" .. mmrl.str_or_none(video_id),
    title = nn(node.title),
    thumbnail = nn(node.previewThumbnailURL),
    duration = mmrl.float_or_none(nn(node.lengthSeconds)),
    view_count = mmrl.int_or_none(nn(node.viewCount)),
  }
end

-- TwitchCollectionIE: one collection's videos, all from one call.
local function extract_collection(url)
  local collection_id = temp_id(url)
  local data = download_gql(collection_id, {
    { "CollectionSideBar", { { "collectionID", collection_id } } },
  }, "Downloading collection GraphQL")
  local first = tbl(data) and tbl(data[1])
  if not first then key_error("0", collection_id) end
  if not tbl(first.data) then key_error("data", collection_id) end
  local collection = first.data.collection
  if collection == nil then key_error("collection", collection_id) end
  if not tbl(collection) then
    -- yt-dlp's own AttributeError, which no extractor catches: printed as it is.
    mmrl.fail("'NoneType' object has no attribute 'get'", nil, { expected = true, bare = true })
  end
  local title = nn(collection.title)
  local items = tbl(collection.items) and collection.items
  if not items then key_error("items", collection_id) end
  if not tbl(items.edges) then key_error("edges", collection_id) end
  local entries = {}
  for _, edge in ipairs(items.edges) do
    local node = tbl(edge) and tbl(edge.node)
    local video = node and video_entry(node)
    if video then entries[#entries + 1] = video end
  end
  return { type = "playlist", id = collection_id, title = title, entries = entries }
end

-- TwitchPlaylistBaseIE: what each channel list asks for and how it reads an entry.
local LISTS = {
  ["twitch:videos"] = {
    operation = "FilterableVideoTower_Videos", entry_kind = "video", edge_kind = "VideoEdge", node_kind = "Video",
    page_limit = 100, entry = video_entry,
  },
  ["twitch:videos:clips"] = {
    -- Twitch skips clips when a page asks for other than 20.
    operation = "ClipsCards__User", entry_kind = "clip", edge_kind = "ClipEdge", node_kind = "Clip",
    page_limit = 20,
    entry = function(node)
      local clip_url = mmrl.url_or_none(nn(node.url))
      if not clip_url then return nil end
      return {
        type = "url", transparent = true, ie = "twitch:clips",
        id = nn(node.id), url = clip_url, title = nn(node.title), thumbnail = nn(node.thumbnailURL),
        duration = mmrl.float_or_none(nn(node.durationSeconds)),
        timestamp = mmrl.unified_timestamp(nn(node.createdAt)),
        view_count = mmrl.int_or_none(nn(node.viewCount)),
        language = nn(node.language),
      }
    end,
  },
  ["twitch:videos:collections"] = {
    operation = "ChannelCollectionsContent", entry_kind = "collection", edge_kind = "CollectionsItemEdge",
    node_kind = "Collection", page_limit = 100,
    entry = function(node)
      local collection_id = nn(node.id)
      if not truthy(collection_id) then return nil end
      return {
        type = "url", transparent = true, ie = "twitch:collection",
        id = collection_id, url = "https://www.twitch.tv/collections/" .. mmrl.str_or_none(collection_id),
        title = nn(node.title), thumbnail = nn(node.thumbnailURL),
        duration = mmrl.float_or_none(nn(node.lengthSeconds)),
        timestamp = mmrl.unified_timestamp(nn(node.updatedAt)),
        view_count = mmrl.int_or_none(nn(node.viewCount)),
      }
    end,
  },
}

-- TwitchPlaylistBaseIE._entries, one page at a time. A token holds the channel, the list's own
-- variables, the page number and the cursor that the last entry so far came with. yt-dlp reads
-- these pages from a generator, so each comes through page(), after the playlist is announced.
-- One page of a channel list: t holds the channel, the query's variables, the page number, the
-- cursor of the page before, and the id an error names when it is read inside an extraction.
list_page = function(list, t)
  local channel_name = t.channel
  local variables = {}
  for _, k in ipairs(mmrl.keys(t.variables)) do variables[#variables + 1] = { k, t.variables[k] } end
  variables[#variables + 1] = { "limit", list.page_limit }
  local cursor = nn(t.cursor)
  if truthy(cursor) then variables[#variables + 1] = { "cursor", cursor } end
  local page = download_gql(channel_name, { { list.operation, variables } },
    "Downloading " .. list.node_kind .. "s GraphQL page " .. t.page)
  -- A channel that doesn't exist: Twitch gives its user an empty id, and yt-dlp stops there
  -- rather than list unrelated videos.
  local first = tbl(page) and tbl(page[1])
  local user = first and tbl(first.data) and tbl(first.data.user)
  if user and user.id == "" then mmrl.fail('Channel "' .. channel_name .. '" not found', t.error_id, { expected = true }) end
  local result = { type = "playlist", entries = {} }
  if not truthy(page) then return result end
  local connection = user and tbl(user[list.entry_kind .. "s"])
  local edges = connection and connection.edges
  if not tbl(edges) or #edges == 0 then return result end
  for _, edge in ipairs(edges) do
    local node = tbl(edge) and edge.__typename == list.edge_kind and tbl(edge.node)
    if node and node.__typename == list.node_kind then
      local entry = list.entry(node)
      if entry then
        cursor = nn(edge.cursor)
        result.entries[#result.entries + 1] = entry
      end
    end
  end
  -- yt-dlp keeps asking while the last entry came with a cursor. A page whose entries bring no
  -- new cursor would make it ask for the same page again without end; mmrl stops there.
  if type(cursor) == "string" and cursor ~= "" and cursor ~= nn(t.cursor) then
    result.next_page = mmrl.json_encode(obj({
      { "channel", channel_name }, { "variables", t.variables }, { "page", t.page + 1 }, { "cursor", cursor },
    }))
  end
  return result
end

local function channel_page(token)
  return list_page(LISTS[NAME], mmrl.json_decode(token))
end

-- The playlist with its id and title and no entries yet; the pages follow through page().
local function channel_list(channel_name, title, variables)
  return {
    type = "playlist", id = channel_name, title = title, entries = {},
    next_page = mmrl.json_encode(obj({
      { "channel", channel_name }, { "variables", obj(variables) }, { "page", 1 }, { "cursor", mmrl.null },
    })),
  }
end

local function first_query_value(url, name, default)
  local values = mmrl.parse_qs(url)[name]
  return values and values[1] or default
end

-- TwitchVideosIE: a channel's videos, of one kind, by date or by views.
local BROADCASTS = {
  archives = { "ARCHIVE", "Past Broadcasts" },
  highlights = { "HIGHLIGHT", "Highlights" },
  uploads = { "UPLOAD", "Uploads" },
  past_premieres = { "PAST_PREMIERE", "Past Premieres" },
  all = { mmrl.null, "All Videos" },
}
local SORTED_BY = { time = "Date", views = "Popular" }

local function extract_videos(url)
  local channel_name = temp_id(url)
  local video_filter = first_query_value(url, "filter", "all")
  local sort = first_query_value(url, "sort", "time")
  local broadcast = BROADCASTS[video_filter] or BROADCASTS.all
  return channel_list(channel_name,
    channel_name .. " - " .. broadcast[2] .. " sorted by " .. (SORTED_BY[sort] or "Date"),
    { { "channelOwnerLogin", channel_name }, { "broadcastType", broadcast[1] }, { "videoSort", sort:upper() } })
end

-- TwitchVideosClipsIE: a channel's top clips over a range of days.
local CLIP_RANGES = {
  ["24hr"] = { "LAST_DAY", "Top 24H" },
  ["7d"] = { "LAST_WEEK", "Top 7D" },
  ["30d"] = { "LAST_MONTH", "Top 30D" },
  all = { "ALL_TIME", "Top All" },
}

local function extract_videos_clips(url)
  local channel_name = temp_id(url)
  local clip = CLIP_RANGES[first_query_value(url, "range", "7d")] or CLIP_RANGES["7d"]
  return channel_list(channel_name, channel_name .. " - Clips " .. clip[2],
    { { "login", channel_name }, { "criteria", obj({ { "filter", clip[1] } }) } })
end

-- TwitchVideosCollectionsIE: a channel's collections.
local function extract_videos_collections(url)
  local channel_name = temp_id(url)
  return channel_list(channel_name, channel_name .. " - Collections", { { "ownerLogin", channel_name } })
end

local EXTRACT = {
  ["twitch:clips"] = extract_clip,
  ["twitch:stream"] = extract_stream,
  ["twitch:collection"] = extract_collection,
  ["twitch:videos"] = extract_videos,
  ["twitch:videos:clips"] = extract_videos_clips,
  ["twitch:videos:collections"] = extract_videos_collections,
}

return {
  name = NAME,
  key = VARIANT and VARIANTS[VARIANT].key or "TwitchVod",
  hosts = VARIANT and VARIANTS[VARIANT].hosts or hosts_with("player.twitch.tv"),
  urls = { VALID },
  variants = (not VARIANT) and VARIANT_NAMES or nil,
  netrc_machine = "twitch",
  login = login,
  extract = EXTRACT[VARIANT] or extract_vod,
  page = LISTS[NAME] and channel_page or nil,
}
