-- Instagram posts, reels and IGTV videos (instagram.com/p/<shortcode>, /reel/, /reels/, /tv/), as yt-dlp's
-- InstagramIE reads them without browser impersonation. Signed out, mmrl asks Instagram's API whether the
-- post can be seen, then reads the post from the data its page carries. With account cookies (--cookies
-- with a "sessionid" cookie), it reads the post from the API instead, and goes back to the signed-out way
-- when the cookies no longer work.
--
-- The same file's "InstagramIOS" variant takes the app's links (instagram://media?id=<media id>), as yt-dlp's
-- InstagramIOSIE: it turns the media id into the post's shortcode and hands the post to the adapter above.
--
-- yt-dlp also asks Instagram's GraphQL API for a signed-out post, but only when it can impersonate a
-- browser, which mmrl does not do; it then reads the post page, as mmrl does.

local VARIANT = ...
local VALID = [[(?P<url>https?://(?:www\.)?instagram\.com(?:/(?!share/)[^/?#]+)?/(?:p|tv|reels?(?!/audio/))/(?P<id>[^/?#&]+))]]
local BASE_URL = "https://www.instagram.com/"
local APP_IDS = { ios = "124024574287414", web = "936619743392459" }
local AUTH_COOKIE = "sessionid"
local COOKIE_DOMAINS = {
  "i.instagram.com", ".i.instagram.com", "www.instagram.com", ".www.instagram.com", "instagram.com", ".instagram.com",
}
local SJS_RE = [[<script\b[^>]+\bdata-sjs>(\{.+?\})</script>]]
local CHARS = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"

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

-- traverse_obj with string keys only.
local function get(root, ...)
  local v = root
  for _, key in ipairs({ ... }) do
    if not is_dict(v) then return nil end
    v = nn(v[key])
    if v == nil then return nil end
  end
  return v
end

-- The values of a list, or of a dict in its order, as traverse_obj's `...`.
local function each(v)
  local out = {}
  if is_list(v) then
    for i = 1, #v do out[#out + 1] = v[i] end
  elseif is_dict(v) then
    for _, k in ipairs(mmrl.keys(v)) do out[#out + 1] = v[k] end
  end
  return out
end

local function str(v)
  v = nn(v)
  if type(v) == "string" then return v end
  return nil
end

-- Python's v[key] on a JSON value; nil where Python raises.
local function index(v, key)
  if v == nil or v == mmrl.null then return nil end
  if math.type(key) == "integer" then
    if type(v) == "string" then
      if key == 0 and #v > 0 then return utf8.char(utf8.codepoint(v, 1)) end
      return nil
    end
    if not is_list(v) then return nil end
    local n = #v
    local i = key < 0 and n + key + 1 or key + 1
    if i < 1 or i > n then return nil end
    return v[i]
  end
  if not is_dict(v) then return nil end
  return v[key]
end

-- ---- Shortcodes and media ids, as yt-dlp's _id_to_pk and _pk_to_id ----

-- A whole number as little-endian base-10^7 limbs, since Instagram's ids can pass 2^63.
local LIMB = 10000000

local function big_to_string(limbs)
  local parts = { tostring(limbs[#limbs]) }
  for i = #limbs - 1, 1, -1 do parts[#parts + 1] = string.format("%07d", limbs[i]) end
  return table.concat(parts)
end

local function big_mul_add(limbs, mul, add)
  local carry = add
  for i = 1, #limbs do
    local v = limbs[i] * mul + carry
    limbs[i] = v % LIMB
    carry = v // LIMB
  end
  while carry > 0 do
    limbs[#limbs + 1] = carry % LIMB
    carry = carry // LIMB
  end
end

-- Python's repr() of a one-character string, for a KeyError's message.
local function char_repr(c)
  if c:find("'", 1, true) and not c:find('"', 1, true) then return '"' .. c .. '"' end
  return "'" .. c:gsub("\\", "\\\\"):gsub("'", "\\'") .. "'"
end

-- Python's KeyError in an extractor: yt-dlp's message names the id and not the extractor.
local function key_error(key, video_id)
  mmrl.fail(video_id .. ": An extractor error has occurred. (caused by KeyError(" .. key .. "))", nil,
            { bare = true, expected = false })
end

-- decode_base_n with Instagram's table. A character outside it is Python's KeyError.
local function id_to_pk(shortcode, video_id)
  local chars = {}
  for _, cp in utf8.codes(shortcode) do chars[#chars + 1] = utf8.char(cp) end
  if #chars > 28 then
    for _ = 1, 28 do table.remove(chars) end
  end
  local limbs = { 0 }
  for _, c in ipairs(chars) do
    local at = #c == 1 and CHARS:find(c, 1, true)
    if not at then
      key_error(char_repr(c), video_id)
    end
    big_mul_add(limbs, 64, at - 1)
  end
  return big_to_string(limbs)
end

-- encode_base_n of int(str(media_id).split('_')[0]); nil where Python's int() fails.
local function pk_to_id(media_id)
  media_id = nn(media_id)
  local text
  if math.type(media_id) == "integer" then
    text = string.format("%d", media_id)
  elseif type(media_id) == "string" then
    text = media_id
  else
    return nil
  end
  text = text:match("^[^_]*")
  local digits = text:match("^%s*%+?(%d+)%s*$")
  if not digits then return nil end
  -- Base 10 to base 64 by long division.
  local num = {}
  for d in digits:gmatch("%d") do num[#num + 1] = tonumber(d) end
  local out = {}
  while true do
    local rem, quotient, started = 0, {}, false
    for _, d in ipairs(num) do
      local v = rem * 10 + d
      local q = v // 64
      rem = v % 64
      if q > 0 or started then
        quotient[#quotient + 1] = q
        started = true
      end
    end
    table.insert(out, 1, CHARS:sub(rem + 1, rem + 1))
    if #quotient == 0 then break end
    num = quotient
  end
  -- encode_base_n(0) is the table's first character, as the loop gives.
  return table.concat(out)
end

-- ---- The account and the API ----

local function app_id()
  local user_input = mmrl.configuration_arg("app_id", { nil }, { ie_key = "Instagram" })[1]
  if user_input == nil then return APP_IDS.web end
  return APP_IDS[user_input] or (user_input ~= "" and user_input) or APP_IDS.web
end

local function api_base()
  if app_id() ~= APP_IDS.web then return "https://i.instagram.com/api/v1" end
  return "https://www.instagram.com/api/v1"
end

local function api_headers()
  return {
    ["X-IG-App-ID"] = app_id(),
    ["X-ASBD-ID"] = "359341",
    ["X-IG-WWW-Claim"] = "0",
    Origin = "https://www.instagram.com",
    Accept = "*/*",
  }
end

local function logged_in()
  return truthy(mmrl.get_cookies(BASE_URL)[AUTH_COOKIE])
end

-- _is_login_redirect: the URL's path is a sign-in page or the site's front page.
local function is_login_redirect(url)
  local path = (url or ""):match("^%a[%w+.-]*://[^/?#]*([^?#]*)") or ""
  return path:sub(1, 15) == "/accounts/login" or path == "/"
end

local lsd_token

-- _real_initialize. yt-dlp keeps the token on the class, so it is read once.
local function initialize(url)
  if logged_in() then
    mmrl.debug("Found Instagram account cookies")
    return
  end
  if lsd_token then return end
  -- Errors here take the id yt-dlp reads from the URL.
  local m = url and mmrl.re_match(VALID, url)
  local temp_id = m and m.id or nil
  mmrl.report("Setting up session")
  local webpage = mmrl.fetch(BASE_URL, {
    require_ok = true, note = "Unable to download webpage", video_id = temp_id,
  }).body
  local eqmc = mmrl.search_json([[<script\b[^>]*\bid="__eqmc"[^>]*>]], webpage, "eqmc JSON", { default = {} })
  lsd_token = str(get(eqmc, "l"))
  if not truthy(lsd_token) then
    lsd_token = mmrl.search_regex([[\["LSD",\[\],\{"token":"([^"]+)"]], webpage, "LSD token", { video_id = temp_id })
  end
end

-- ---- Posts ----

local function int(v)
  return mmrl.int_or_none(nn(v))
end

-- _extract_product_media
local function product_media(media, video_id)
  local out = { id = pk_to_id(get(media, "pk")), formats = {} }
  local vcodec = str(get(media, "video_codec"))
  local acodec = get(media, "has_audio") == false and "none" or nil
  for _, v in ipairs(each(get(media, "video_versions"))) do
    local url = mmrl.url_or_none(get(v, "url"))
    if url then
      -- yt-dlp's path also names `type`, but its branch never yields it, so only a text `id` counts.
      local format_id = str(get(v, "id"))
      out.formats[#out.formats + 1] = {
        kind = "video", url = url, format_id = format_id,
        width = int(get(v, "width")), height = int(get(v, "height")),
        vcodec = vcodec, acodec = acodec,
      }
    end
  end
  local dash = str(get(media, "video_dash_manifest"))
  if dash then
    local formats, err = mmrl.mpd_formats(dash, "", { id = "dash" })
    if not formats then mmrl.fail("Failed to parse XML (caused by " .. tostring(err) .. ")", out.id, { expected = false }) end
    for _, f in ipairs(formats) do out.formats[#out.formats + 1] = f end
  end
  out.duration = mmrl.float_or_none(nn(get(media, "video_duration")))
  local thumbnails = {}
  for _, c in ipairs(each(get(media, "image_versions2", "candidates"))) do
    local url = mmrl.url_or_none(get(c, "url"))
    if url then
      local t = mmrl.ordered()
      t.url = url
      local width, height = get(c, "width"), get(c, "height")
      if math.type(width) == "integer" then t.width = width end
      if math.type(height) == "integer" then t.height = height end
      table.insert(thumbnails, 1, t)
    end
  end
  out.thumbnails = thumbnails
  return out
end

local function video_of(info, media, comments)
  local v = mmrl.ordered()
  for _, k in ipairs(mmrl.keys(info)) do v[k] = info[k] end
  v.type = "video"
  v.id = media.id
  v.media = media.formats
  v.duration = media.duration
  v.thumbnails = media.thumbnails
  v.comments = comments
  return v
end

-- _extract_product(product_info, video_id, get_comments=False); comments are the post's, or nil.
local function product(info_in, video_id, comments)
  if is_list(info_in) then info_in = nn(info_in[1]) end
  local info = mmrl.ordered()
  info.id = video_id
  local username = str(get(info_in, "user", "username"))
  if username then info.title = "Video by " .. username end
  local pk_id = pk_to_id(get(info_in, "pk"))
  if pk_id then info.id = pk_id end
  info.title = str(get(info_in, "title")) or info.title
  info.description = str(get(info_in, "caption", "text"))
  info.channel = username
  info.uploader_id = mmrl.str_or_none(nn(get(info_in, "user", "pk")))
  info.uploader = str(get(info_in, "user", "full_name"))
  info.timestamp = int(get(info_in, "taken_at"))
  info.view_count = int(get(info_in, "view_count"))
  info.like_count = int(get(info_in, "like_count"))
  info.comment_count = int(get(info_in, "comment_count"))
  info.http_headers = { Referer = "https://www.instagram.com/" }

  local carousel = {}
  for _, m in ipairs(each(get(info_in, "carousel_media"))) do
    if is_dict(m) then carousel[#carousel + 1] = m end
  end
  if #carousel > 0 then
    local playlist = mmrl.ordered()
    for _, k in ipairs(mmrl.keys(info)) do playlist[k] = info[k] end
    playlist.type = "playlist"
    playlist.title = info.channel and ("Post by " .. info.channel) or nil
    playlist.entries = {}
    for i, m in ipairs(carousel) do
      playlist.entries[i] = video_of(info, product_media(m), comments)
    end
    return playlist
  end
  return video_of(info, product_media(info_in), comments)
end

-- The post in the page's server data: the first truthy xig_polaris_media dict in a
-- RelayPrefetchedStreamCache entry.
local function page_media(webpage)
  for _, m in ipairs(mmrl.re_findall(SJS_RE, webpage)) do
    local ok, data = pcall(mmrl.json_decode, type(m) == "table" and m[1] or m)
    if ok then
      for _, a in ipairs(each(get(data, "require"))) do
        for _, b in ipairs(each(a)) do
          for _, c in ipairs(each(b)) do
            for _, e in ipairs(each(get(c, "__bbox", "require"))) do
              if index(e, 0) == "RelayPrefetchedStreamCache" then
                for _, f in ipairs(each(e)) do
                  for _, g in ipairs(each(f)) do
                    local media = index(index(index(index(g, "__bbox"), "result"), "data"), "xig_polaris_media")
                    if truthy(media) and is_dict(media) then return media end
                  end
                end
              end
            end
          end
        end
      end
    end
  end
  return nil
end

local function login_required(text, video_id)
  mmrl.fail(text .. ". " .. mmrl.login_hint(), video_id)
end

local function extract(url)
  local m = mmrl.re_match(VALID, url)
  local video_id = m.id
  url = m.url
  local media_id = id_to_pk(video_id, video_id)

  if logged_in() then
    mmrl.report(video_id .. ": Downloading video info")
    local r = mmrl.fetch(api_base() .. "/media/" .. media_id .. "/info/", { headers = api_headers() })
    if r.status >= 200 and r.status < 300 then
      local data = mmrl.parse_json(r.body, video_id)
      -- Python's ['items'][0]: a KeyError reaches yt-dlp's report as one, an IndexError as its bare text.
      local items = index(data, "items")
      if items == nil then key_error("'items'", video_id) end
      local item = index(items, 0)
      if item == nil then
        if is_list(items) then mmrl.fail("list index out of range", nil, { bare = true }) end
        key_error("0", video_id)
      end
      return product(item, nil, nil)
    end
    -- Only an HTTP error that ends on a sign-in page means the cookies have run out.
    if not is_login_redirect(r.url) then
      mmrl.http_error(r, { note = "Video info extraction failed", video_id = video_id })
    end
    mmrl.warn("The provided Instagram account cookies are no longer valid")
    for _, domain in ipairs(COOKIE_DOMAINS) do mmrl.clear_cookie(domain, AUTH_COOKIE) end
    initialize(url)
  end

  mmrl.report(video_id .. ": Checking post accessibility")
  local api_check = {}
  local r = mmrl.fetch(api_base() .. "/web/get_ruling_for_content/?" .. mmrl.urllib.urlencode({
    { "content_type", "MEDIA" }, { "target_id", media_id },
  }), { headers = api_headers(), fatal = false, warn = false })
  if r and r.status >= 200 and r.status < 300 then
    local parsed = mmrl.parse_json(r.body, video_id, { fatal = false, errnote = false })
    if parsed ~= nil and parsed ~= mmrl.null then api_check = parsed end
  end

  if mmrl.get_cookies("https://www.instagram.com").csrftoken == nil then
    mmrl.warn("No CSRF token set by Instagram API", video_id)
  elseif get(api_check, "status") ~= "ok" then
    mmrl.warn("Instagram API is not granting access", video_id)
  end

  local error = mmrl.join_nonempty({ nn(get(api_check, "title")) or false, nn(get(api_check, "description")) or false },
                                   { delim = ": " })
  if error:find("Restricted Video", 1, true) then
    login_required(error, video_id)
  elseif error ~= "" then
    mmrl.fail(error, video_id)
  elseif utf8.len(video_id) > 28 then
    -- A private post's id is its shortcode and 28 more characters.
    login_required("This content is only available for registered users who follow this account", video_id)
  end

  mmrl.report(video_id .. ": Downloading webpage")
  local page = mmrl.fetch("https://www.instagram.com/p/" .. video_id, {
    require_ok = true, note = "Unable to download webpage", video_id = video_id,
  })
  if is_login_redirect(page.url) then
    login_required("The webpage request was redirected to the login page. " ..
                   "You have exceeded the rate-limit for accessing posts anonymously", video_id)
  end
  local media = page_media(page.body)
  local product_info = get(media, "if_not_gated_logged_out")
  if not is_dict(product_info) then product_info = nil end

  if not product_info then
    mmrl.fail("Instagram sent an empty media response. Check if this post is accessible in your " ..
              "browser without being logged-in. If it is not, then u" .. mmrl.login_hint():sub(2) .. ". " ..
              "Otherwise, if the post is accessible in browser without being logged-in" ..
              mmrl.bug_reports_message(","), video_id)
  end

  local comments = {}
  for _, edge in ipairs(each(get(media, "comments_connection", "edges"))) do
    local node = get(edge, "node")
    if truthy(index(node, "text")) then
      local c = {}
      c.author = str(get(node, "user", "username"))
      c.author_id = mmrl.str_or_none(nn(get(node, "user", "pk")))
      c.id = mmrl.str_or_none(nn(get(node, "pk")))
      c.text = str(get(node, "text"))
      c.timestamp = int(get(node, "created_at"))
      c.like_count = int(get(node, "comment_like_count"))
      comments[#comments + 1] = c
    end
  end

  local info = product(product_info, video_id, comments)
  if info.type ~= "playlist" and #info.media == 0 then
    mmrl.raise_no_formats("There is no video in this post", nil, { temp_id = video_id })
  end
  return info
end

-- ---- App links ----

local IOS_VALID = [[instagram://media\?id=(?P<id>[\d_]+)]]

local function extract_ios(url)
  local video_id = pk_to_id(mmrl.re_match(IOS_VALID, url).id)
  return { type = "url", url = "http://instagram.com/tv/" .. video_id, ie = "Instagram", id = video_id }
end

if VARIANT == "InstagramIOS" then
  return {
    name = "InstagramIOS",
    key = "InstagramIOS",
    schemes = { "instagram" },
    urls = { IOS_VALID },
    extract = extract_ios,
  }
end

return {
  name = "Instagram",
  key = "Instagram",
  hosts = { "instagram.com", "www.instagram.com" },
  urls = { VALID },
  variants = { "InstagramIOS" },
  initialize = initialize,
  extract = extract,
}
