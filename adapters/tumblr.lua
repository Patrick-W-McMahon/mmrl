-- Tumblr posts (<blog>.tumblr.com/post/<id> and www.tumblr.com/<blog>/<id>), as yt-dlp's TumblrIE reads
-- them: the post's page, and with the API token from Tumblr's sign-in page the post itself from Tumblr's
-- API. A video Tumblr hosts comes from the page or the post, in two qualities when its player page has
-- them; a video the post embeds from another site becomes that site's page.
--
-- Where yt-dlp's extractor crashes (Python's UnboundLocalError when the player page gives formats and
-- the post lists no video, a TypeError when a text block has no text), mmrl goes on: the thumbnail then
-- comes from the page, and a text block without text is left out of the description.

local VALID = [[https?://(?P<blog_name_1>[^/?#&]+)\.tumblr\.com/(?:post|video|(?P<blog_name_2>[a-zA-Z\d-]+))/(?P<id>[0-9]+)(?:$|[/?#])]]
local LOGIN_URL = "https://www.tumblr.com/login"
local OAUTH_URL = "https://www.tumblr.com/api/v2/oauth2/token"

-- yt-dlp's _providers: the adapter that plays an embed, or none (url_result without an extractor).
local PROVIDERS = {
  instagram = "Instagram",
  vimeo = "vimeo",
  youtube = "Youtube",
  dailymotion = "dailymotion",
  tiktok = "TikTok",
  twitch_live = "twitch:stream",
  bandcamp = false,
  soundcloud = false,
}
-- Known not to work: podcasts can't be embedded.
local UNSUPPORTED = { spotify = true }

local function nn(v)
  if v == mmrl.null then return nil end
  return v
end

local function is_list(v)
  return type(v) == "table" and v ~= mmrl.null and mmrl.json_encode(v):sub(1, 1) == "["
end

local function is_dict(v)
  return type(v) == "table" and v ~= mmrl.null and not is_list(v)
end

-- Python truthiness of a JSON value.
local function truthy(v)
  v = nn(v)
  if v == nil or v == false or v == 0 or v == "" then return false end
  if type(v) == "table" then return next(v) ~= nil end
  return true
end

-- traverse_obj with list indexes counted from 0.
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

-- The values of a list, or of a dict in its order, as traverse_obj's `...`.
local function each(v)
  local out = {}
  if is_list(v) then
    for i = 1, #v do out[#out + 1] = nn(v[i]) end
  elseif is_dict(v) then
    for _, k in ipairs(mmrl.keys(v)) do out[#out + 1] = nn(v[k]) end
  end
  return out
end

local access_token
local token_tried = false

-- yt-dlp's _initialize_pre_login: the API token on the sign-in page.
local function pre_login()
  token_tried = true
  access_token = nil
  mmrl.report("Downloading login page")
  local r = mmrl.fetch(LOGIN_URL, { fatal = false })
  if r then
    access_token = mmrl.search_regex([["API_TOKEN":\s*"(\w+)"]], r.body, "API access token", { fatal = false })
  end
  if not truthy(access_token) then
    access_token = nil
    mmrl.warn("Failed to get access token; metadata will be missing and some videos may not work")
  end
end

local function call_login(data)
  local pairs_ = {}
  for _, k in ipairs({ "password", "grant_type", "username", "tfa_token" }) do
    if data[k] ~= nil then pairs_[#pairs_ + 1] = { k, data[k] } end
  end
  local statuses = {}
  for s = 400, 499 do statuses[#statuses + 1] = s end
  mmrl.report("Logging in")
  local r = mmrl.fetch(OAUTH_URL, {
    method = "POST",
    body = mmrl.urllib.urlencode(pairs_),
    headers = {
      ["Content-Type"] = "application/x-www-form-urlencoded",
      Authorization = "Bearer " .. access_token,
    },
    fatal = false, note = "Login failed", expected_status = statuses,
  })
  if not r then return nil end
  return mmrl.parse_json(r.body, nil, { fatal = false })
end

local function login(username, password, url)
  pre_login()
  if not access_token then return end
  local data = { password = password, grant_type = "password", username = username }
  local code = mmrl.twofactor_given()
  if code then data.tfa_token = code end
  local response = call_login(data)
  if get(response, "error") == "tfa_required" then
    data.tfa_token = mmrl.twofactor()
    response = call_login(data)
  end
  if truthy(get(response, "error")) then
    local parts = {}
    for _, k in ipairs({ "error", "error_description" }) do
      local v = get(response, k)
      if type(v) == "string" then parts[#parts + 1] = v end
    end
    -- yt-dlp's error takes the id it reads from the URL.
    local m = mmrl.re_match(VALID, url or "")
    mmrl.fail("API returned error " .. table.concat(parts, ": "), m and m.id or nil, { expected = false })
  end
end

local function int(v)
  return mmrl.int_or_none(nn(v))
end

local function extract(url)
  local m = mmrl.re_match(VALID, url)
  if not m then return nil end
  local blog = m.blog_name_2 or m.blog_name_1
  local video_id = m.id

  url = "http://" .. blog .. ".tumblr.com/post/" .. video_id
  mmrl.report(video_id .. ": Downloading webpage")
  -- The WhatsApp user agent gets past Tumblr's problems.
  local page = mmrl.fetch(url, { require_ok = true, note = "Unable to download webpage", video_id = video_id, headers = { ["User-Agent"] = "WhatsApp/2.0" } })
  local webpage, redirect_url = page.body, page.url

  local api_only = mmrl.search_regex([[(tumblr.com|^)/(safe-mode|login_required|blog/view)]], redirect_url,
    "redirect", { default = mmrl.null }) ~= nil

  if api_only and not access_token then
    mmrl.fail("Cannot get data for dashboard-only post without access token", video_id, { expected = false })
  end

  local post = {}
  if access_token then
    mmrl.report(video_id .. ": Downloading JSON metadata")
    local r = mmrl.fetch("https://www.tumblr.com/api/v2/blog/" .. blog .. "/posts/" .. video_id .. "/permalink", {
      fatal = false, note = "Unable to download JSON metadata", video_id = video_id,
      headers = { Authorization = "Bearer " .. access_token },
    })
    if r then
      local value = mmrl.parse_json(r.body, video_id, { fatal = false })
      local element = get(value, "response", "timeline", "elements", 0)
      if is_dict(element) and truthy(element) then post = element end
    end
  end

  -- The original post's blocks, then this post's: a reblog's own words come after the original's.
  local content = {}
  for _, root in ipairs({ get(post, "trail", 0) or false, post }) do
    for _, item in ipairs(each(root and get(root, "content"))) do
      if is_dict(item) then content[#content + 1] = item end
    end
  end

  local description
  if #content > 0 then
    local texts = {}
    for _, item in ipairs(content) do
      if nn(item.type) == "text" and type(nn(item.text)) == "string" then texts[#texts + 1] = item.text end
    end
    description = table.concat(texts, "\n\n")
    if description == "" then description = nil end
  else
    description = mmrl.og_search_description(webpage, { default = mmrl.null })
  end

  local uploader_id = get(post, "reblogged_root_name")
  if uploader_id == nil then uploader_id = get(post, "blog_name") end

  local title = get(post, "summary")
  if not truthy(title) then
    if api_only then
      title = blog
    else
      title = mmrl.html_search_regex([[(?s)<title>(?P<title>.*?)(?: \| Tumblr)?</title>]], webpage, "title",
        { default = blog })
    end
  end

  local timestamp = int(get(post, "trail", 0, "post", "timestamp"))
  if timestamp == nil then timestamp = int(get(post, "timestamp")) end
  local tags = {}
  for _, t in ipairs(each(get(post, "tags"))) do
    if type(t) == "string" then tags[#tags + 1] = t end
  end
  local nsfw = get(post, "is_nsfw")
  local age_limit
  if nsfw == true or nsfw == 1 then age_limit = 18 elseif nsfw == false or nsfw == 0 then age_limit = 0 end

  local info = mmrl.ordered()
  info.id = video_id
  info.title = title
  info.description = description
  info.uploader_id = uploader_id
  if truthy(uploader_id) then info.uploader_url = "https://" .. tostring(uploader_id) .. ".tumblr.com/" end
  info.timestamp = timestamp
  info.like_count = int(get(post, "like_count"))
  info.repost_count = int(get(post, "reblog_count"))
  if #tags > 0 then info.tags = tags end
  info.age_limit = age_limit

  -- Tumblr's own video.
  local fallback
  local formats = {}
  local video_url = mmrl.og_search_video_url(webpage, { default = mmrl.null })
  -- Videos from other sites.
  local entries = {}
  local ignored, ignored_order = {}, {}
  local unknown, unknown_order = {}, {}
  local last_video

  for _, video in ipairs(content) do
    local kind = nn(video.type)
    if kind == "video" or kind == "audio" then
      last_video = video
      local media = nn(video.media)
      if not truthy(media) then media = {} end
      if api_only and not truthy(get(media, "url")) and not truthy(get(video, "url")) then
        mmrl.fail("Failed to find video data for dashboard-only post", video_id, { expected = false })
      end
      local provider = nn(video.provider)
      if provider == nil or provider == "tumblr" then
        local width = get(media, "width")
        if not truthy(width) then
          width = mmrl.og_search_property("video:width", webpage, nil, { default = mmrl.null })
        end
        local height = get(media, "height")
        if not truthy(height) then
          height = mmrl.og_search_property("video:height", webpage, nil, { default = mmrl.null })
        end
        local media_url = get(media, "url")
        if not truthy(media_url) then media_url = video_url end
        fallback = { url = media_url, width = int(width), height = int(height) }
      elseif UNSUPPORTED[provider] then
        if not ignored[provider] then
          ignored[provider] = true
          ignored_order[#ignored_order + 1] = provider
        end
      else
        if truthy(provider) and PROVIDERS[provider] == nil and not unknown[tostring(provider)] then
          unknown[tostring(provider)] = true
          unknown_order[#unknown_order + 1] = tostring(provider)
        end
        local link = get(video, "url")
        if truthy(link) then
          local ie = PROVIDERS[provider]
          if ie == nil then ie = false end
          entries[#entries + 1] = { type = "url", url = link, ie = ie }
        end
      end
    end
  end

  local duration
  -- The player page can give the duration, and sometimes two qualities.
  local iframe_url = mmrl.search_regex("src='(https?://www\\.tumblr\\.com/video/" .. blog .. "/" .. video_id ..
    "/[^']+)'", webpage, "iframe url", { default = mmrl.null })
  if iframe_url then
    mmrl.report(video_id .. ": Downloading iframe page")
    local iframe = mmrl.fetch(iframe_url, { require_ok = true, note = "Unable to download webpage", video_id = video_id, headers = { Referer = redirect_url } }).body
    local raw = mmrl.search_regex([[data-crt-options=(["\'])(?P<options>.+?)\1]], iframe, "hd video url",
      { default = "", group = "options" })
    local options = mmrl.parse_json(raw, video_id, { fatal = false })
    if truthy(options) and is_dict(options) then
      duration = int(options.duration)
      local hd_url = nn(options.hdUrl)
      if truthy(hd_url) then
        -- Other width and height may be wrong, so only the file names give the height.
        local sources = {}
        local sd_url = mmrl.search_regex([[<source[^>]+src=(["\'])(?P<url>.+?)\1]], iframe, "sd video url",
          { default = mmrl.null, group = "url" })
        if sd_url then sources[#sources + 1] = { sd_url, "sd" } end
        sources[#sources + 1] = { hd_url, "hd" }
        for i, source in ipairs(sources) do
          local height = mmrl.search_regex([[_(\d+)\.\w+$]], tostring(source[1]), "height", { default = mmrl.null })
          formats[#formats + 1] = {
            url = source[1], format_id = source[2], height = mmrl.int_or_none(height), quality = i - 1,
          }
        end
      end
    end
  end

  if #formats == 0 and fallback then formats[1] = fallback end

  if #formats > 0 then
    local thumbnail = last_video and mmrl.url_or_none(get(last_video, "poster", 0, "url"))
    if not thumbnail then thumbnail = mmrl.og_search_thumbnail(webpage, { default = mmrl.null }) end
    local own = mmrl.ordered()
    for _, k in ipairs(mmrl.keys(info)) do own[k] = info[k] end
    own.type = "video"
    own.media = {}
    for i, f in ipairs(formats) do
      local media = { kind = "video", url = f.url, format_id = f.format_id, quality = f.quality }
      media.width, media.height = f.width, f.height
      own.media[i] = media
    end
    own.duration = duration
    own.thumbnail = thumbnail
    -- Tumblr's own video comes before the embeds.
    table.insert(entries, 1, own)
  end

  if #ignored_order > 0 then
    local names = table.concat(ignored_order, ", ")
    if #entries == 0 then
      mmrl.fail("None of embed providers are supported: " .. names, video_id)
    end
    mmrl.warn("Skipped embeds from unsupported providers: " .. names, video_id)
  end
  if #unknown_order > 0 then
    mmrl.warn("Unrecognized providers, please report: " .. table.concat(unknown_order, ", "), video_id)
  end

  if #entries == 0 then
    mmrl.raise_no_formats("No video could be found in this post", video_id)
  end
  if #entries == 1 then return entries[1] end
  local result = mmrl.ordered()
  for _, k in ipairs(mmrl.keys(info)) do result[k] = info[k] end
  result.type = "playlist"
  result.entries = entries
  return result
end

return {
  name = "Tumblr",
  key = "Tumblr",
  hosts = { "*.tumblr.com" },
  urls = { VALID },
  netrc_machine = "tumblr",
  login = login,
  initialize = function()
    if not token_tried then pre_login() end
  end,
  extract = extract,
}
