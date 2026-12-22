-- X (Twitter) posts (twitter.com/<user>/status/<id>, x.com, mobile.twitter.com, i/web/status), as yt-dlp's
-- TwitterIE reads them: from X's GraphQL API with a guest token (or account cookies), or, with
-- --extractor-args twitter:api=legacy or api=syndication, from the older API or the embed service. When
-- the API limits the rate, it falls back to the embed service, as yt-dlp does.
--
-- The same file's "twitter:shortener" variant follows t.co links (https://t.co/<code>, tco:<code>), as
-- yt-dlp's TwitterShortenerIE.

local VARIANT = ...

local BASE_REGEX = [[https?://(?:(?:www|m(?:obile)?)\.)?(?:(?:twitter|x)\.com|twitter3e4tixl4xyajtrzo62zg5vztmjuricljdp2c5kshju4avyoid\.onion)/]]
local VALID = BASE_REGEX .. [[(?:(?:i/web|[^/]+)/status|statuses)/(?P<id>\d+)(?:/(?:video|photo)/(?P<index>\d+))?]]
local HOSTS = {
  "twitter.com", "www.twitter.com", "m.twitter.com", "mobile.twitter.com",
  "x.com", "www.x.com", "m.x.com", "mobile.x.com",
  "twitter3e4tixl4xyajtrzo62zg5vztmjuricljdp2c5kshju4avyoid.onion",
  "www.twitter3e4tixl4xyajtrzo62zg5vztmjuricljdp2c5kshju4avyoid.onion",
  "m.twitter3e4tixl4xyajtrzo62zg5vztmjuricljdp2c5kshju4avyoid.onion",
  "mobile.twitter3e4tixl4xyajtrzo62zg5vztmjuricljdp2c5kshju4avyoid.onion",
}

local API_BASE = "https://api.x.com/1.1/"
local GRAPHQL_API_BASE = "https://x.com/i/api/graphql/"
local GRAPHQL_ENDPOINT = "2ICDjqPd81tulZcYrtpTuQ/TweetResultByRestId"
-- The bearer tokens of X's own web clients, which yt-dlp sends too.
local AUTH = "AAAAAAAAAAAAAAAAAAAAANRILgAAAAAAnNwIzUejRCOuH5E6I8xnZz4puTs%3D1Zv7ttfk8LF81IUq16cHjhLTvJu4FA33AGWWjCpTnA"
local LEGACY_AUTH = "AAAAAAAAAAAAAAAAAAAAAIK1zgAAAAAA2tUWuhGZ2JceoId5GwYWU5GspY4%3DUq7gzFoCZs1QfwGoVdvSac3IniczZEYXIcDyumCauIXpcAPorE"
local MEDIA_ID_RE = [[_video/(\d+)/]]
local VMAP_NS = "http://twitter.com/schema/videoVMapV2.xsd"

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

local function truthy(v)
  v = nn(v)
  if v == nil or v == false or v == 0 or v == "" then return false end
  if type(v) == "table" then return next(v) ~= nil end
  return true
end

-- traverse_obj along dict keys and list indexes; nil where the path breaks.
local function get(v, ...)
  for _, k in ipairs({ ... }) do
    v = nn(v)
    if type(v) ~= "table" then return nil end
    if type(k) == "number" then
      if not is_list(v) then return nil end
      v = v[k + 1]
    else
      if is_list(v) then return nil end
      v = v[k]
    end
  end
  return nn(v)
end

local function dict_or_nil(v)
  if is_dict(v) then return v end
  return nil
end

local function list_of(v)
  if is_list(v) then return v end
  return {}
end

-- The values of a dict in its order, or the items of a list.
local function values(v)
  if is_list(v) then return v end
  local out = {}
  if is_dict(v) then
    for _, k in ipairs(mmrl.keys(v)) do out[#out + 1] = v[k] end
  end
  return out
end

local function str(v)
  v = nn(v)
  if type(v) == "string" then return v end
  return nil
end

local function shallow_copy(t)
  local out = mmrl.ordered()
  for _, k in ipairs(mmrl.keys(t)) do out[k] = t[k] end
  return out
end

local function login_required(text, video_id)
  mmrl.fail(text .. ". " .. mmrl.login_hint(), video_id)
end

local function remove_end(s, ending)
  if s and ending ~= "" and s:sub(-#ending) == ending then return s:sub(1, #s - #ending) end
  return s
end

-- ---- The syndication token: JavaScript's Number.prototype.toString(36) ----

local ALPHABET = "0123456789abcdefghijklmnopqrstuvwxyz"

local function ulp(x)
  -- The gap between x (finite, above 0) and the next double up.
  local e = math.floor(math.log(x, 2))
  while 2.0 ^ e > x do e = e - 1 end
  while 2.0 ^ (e + 1) <= x do e = e + 1 end
  if e < -1022 then e = -1022 end
  return 2.0 ^ (e - 52)
end

-- yt-dlp's js_number_to_string for a radix other than 10.
local function js_number_to_string(val, radix)
  if val ~= val then return "NaN" end
  if val == 0 then return "0" end
  if val == math.huge then return "Infinity" end
  if val == -math.huge then return "-Infinity" end
  local digits = {} -- -2 stands for "."
  local sign = val < 0
  val = math.abs(val)
  local integer, fraction = math.modf(val)
  local delta = math.max(2.0 ^ -1074, ulp(val) / 2)
  if fraction >= delta then digits[#digits + 1] = -2 end
  while fraction >= delta do
    delta = delta * radix
    local digit
    digit, fraction = math.modf(fraction * radix)
    digits[#digits + 1] = math.tointeger(digit)
    local needs_rounding = fraction > 0.5 or (fraction == 0.5 and (math.tointeger(digit) & 1) == 1)
    if needs_rounding and fraction + delta > 1 then
      local carried = false
      for index = #digits, 2, -1 do
        if digits[index] + 1 < radix then
          digits[index] = digits[index] + 1
          carried = true
          break
        end
        digits[index] = nil
      end
      if not carried then integer = integer + 1 end
      break
    end
  end
  local int = math.tointeger(integer) or math.floor(integer)
  local head = {}
  repeat
    head[#head + 1] = int % radix
    int = int // radix
  until int <= 0
  local out = {}
  if sign then out[#out + 1] = "-" end
  for i = #head, 1, -1 do out[#out + 1] = ALPHABET:sub(head[i] + 1, head[i] + 1) end
  for _, d in ipairs(digits) do
    out[#out + 1] = d == -2 and "." or ALPHABET:sub(d + 1, d + 1)
  end
  return table.concat(out)
end

local function syndication_token(twid)
  local n = math.tointeger(tonumber(twid)) or tonumber(twid)
  local text = js_number_to_string((n + 0.0) / 1e15 * math.pi, 36)
  return (text:gsub("[0.]", ""))
end

-- ---- The API ----

local function selected_api()
  return mmrl.configuration_arg("api", { "graphql" }, { ie_key = "Twitter" })[1]
end

local function api_cookies()
  return mmrl.get_cookies(API_BASE) or {}
end

local function is_logged_in()
  return truthy(api_cookies().auth_token)
end

local function base_headers(legacy)
  local bearer = (legacy and not is_logged_in()) and LEGACY_AUTH or AUTH
  local headers = { Authorization = "Bearer " .. bearer }
  local ct0 = api_cookies().ct0
  if ct0 ~= nil then headers["x-csrf-token"] = ct0 end
  return headers
end

-- An HTTP error yt-dlp would raise; the 429 one is caught by extract_status.
local RateLimited = {}

local function check_status(r, note, video_id, allowed)
  if r.status >= 200 and r.status < 300 then return end
  for _, s in ipairs(allowed or {}) do
    if r.status == s then return end
  end
  if r.status == 429 then error(RateLimited, 0) end
  mmrl.http_error(r, { note = note, video_id = video_id })
end

local function fetch_guest_token(display_id)
  mmrl.report(display_id .. ": Downloading guest token")
  local r = mmrl.fetch(API_BASE .. "guest/activate.json", {
    method = "POST", body = "",
    headers = base_headers(display_id ~= nil and selected_api() == "legacy"),
  })
  check_status(r, "Unable to download JSON metadata", display_id)
  local token = str(get(mmrl.parse_json(r.body, display_id), "guest_token"))
  if not token then mmrl.fail("Could not retrieve guest token", display_id, { expected = false }) end
  return token
end

local function call_api(path, video_id, query, graphql)
  local headers = base_headers(not graphql and selected_api() == "legacy")
  if is_logged_in() then
    headers["x-twitter-auth-type"] = "OAuth2Session"
    headers["x-twitter-client-language"] = "en"
    headers["x-twitter-active-user"] = "yes"
  else
    headers["x-guest-token"] = fetch_guest_token(video_id)
  end
  local allowed = graphql and { 400, 401, 403, 404 } or { 403 }
  local url = (graphql and GRAPHQL_API_BASE or API_BASE) .. path
  if query then url = mmrl.update_url_query(url, query) end
  mmrl.report(video_id .. ": Downloading " .. (graphql and "GraphQL" or "legacy API") .. " JSON")
  local r = mmrl.fetch(url, { headers = headers })
  check_status(r, "Unable to download JSON metadata", video_id, allowed)
  local result = mmrl.parse_json(r.body, video_id)

  -- yt-dlp joins a set of the messages; one message reads the same either way.
  local messages, seen = {}, {}
  for _, e in ipairs(list_of(get(result, "errors"))) do
    local m = str(get(e, "message"))
    if m and not seen[m] then
      seen[m] = true
      messages[#messages + 1] = m
    end
  end
  local error_msg = table.concat(messages, ", ")
  if error_msg ~= "" then
    if error_msg:lower() == "dependency: unspecified" then
      mmrl.debug('Ignoring Twitter API error: "' .. error_msg .. '"')
    elseif error_msg:lower():find("not authorized", 1, true) then
      login_required(remove_end(error_msg, "."), video_id)
    else
      mmrl.fail("Error(s) while querying API: " .. error_msg, video_id, { expected = false })
    end
  end
  return result
end

-- Compact JSON, as yt-dlp's json.dumps(separators=(",", ":")), for the flat objects of scalars a GraphQL query sends.
local function json(v)
  local parts = {}
  for _, k in ipairs(mmrl.keys(v)) do
    parts[#parts + 1] = mmrl.json_encode(k) .. ":" .. mmrl.json_encode(v[k])
  end
  return "{" .. table.concat(parts, ",") .. "}"
end

local function ordered(pairs_list)
  local t = mmrl.ordered()
  for _, pair in ipairs(pairs_list) do t[pair[1]] = pair[2] end
  return t
end

-- yt-dlp's _call_graphql_api: each part of the query as compact JSON, and the answer's "data".
local function call_graphql_api(endpoint, media_id, query)
  return get(call_api(endpoint, media_id, query, true), "data")
end

local function graphql_query(media_id)
  local variables = mmrl.ordered()
  variables.tweetId = media_id
  variables.withCommunity = false
  variables.includePromotedContent = false
  variables.withVoice = false
  local features = mmrl.ordered()
  for _, pair in ipairs({
    { "creator_subscriptions_tweet_preview_api_enabled", true },
    { "tweetypie_unmention_optimization_enabled", true },
    { "responsive_web_edit_tweet_api_enabled", true },
    { "graphql_is_translatable_rweb_tweet_is_translatable_enabled", true },
    { "view_counts_everywhere_api_enabled", true },
    { "longform_notetweets_consumption_enabled", true },
    { "responsive_web_twitter_article_tweet_consumption_enabled", false },
    { "tweet_awards_web_tipping_enabled", false },
    { "freedom_of_speech_not_reach_fetch_enabled", true },
    { "standardized_nudges_misinfo", true },
    { "tweet_with_visibility_results_prefer_gql_limited_actions_policy_enabled", true },
    { "longform_notetweets_rich_text_read_enabled", true },
    { "longform_notetweets_inline_media_enabled", true },
    { "responsive_web_graphql_exclude_directive_enabled", true },
    { "verified_phone_label_enabled", false },
    { "responsive_web_media_download_video_enabled", false },
    { "responsive_web_graphql_skip_user_profile_image_extensions_enabled", false },
    { "responsive_web_graphql_timeline_navigation_enabled", true },
    { "responsive_web_enhance_cards_enabled", false },
  }) do
    features[pair[1]] = pair[2]
  end
  local toggles = mmrl.ordered()
  toggles.withArticleRichContentState = false
  return {
    { "variables", json(variables) },
    { "features", json(features) },
    { "fieldToggles", json(toggles) },
  }
end

local function graphql_to_legacy(data, twid)
  local result = dict_or_nil(get(data, "tweetResult", "result")) or {}
  local typename = nn(result.__typename)
  if typename ~= "Tweet" and typename ~= "TweetWithVisibilityResults" and typename ~= "TweetTombstone"
      and typename ~= "TweetUnavailable" and typename ~= nil then
    mmrl.warn("Unknown typename: " .. tostring(typename), twid, { once = true })
  end

  if result.tombstone ~= nil then
    local cause = remove_end(str(get(result, "tombstone", "text", "text")), ". Learn more")
    mmrl.fail("Twitter API says: " .. ((cause and cause ~= "") and cause or "Unknown error"), twid)
  elseif typename == "TweetUnavailable" then
    local reason = nn(result.reason)
    if reason == "NsfwLoggedOut" or reason == "NsfwViewerHasNoStatedAge" then
      login_required("NSFW tweet requires authentication", twid)
    elseif reason == "Protected" then
      login_required("You are not authorized to view this protected tweet", twid)
    end
    mmrl.fail(truthy(reason) and tostring(reason) or "Requested tweet is unavailable", twid)
  elseif typename == "TweetWithVisibilityResults" then
    result = dict_or_nil(get(result, "tweet")) or {}
  end

  local status = dict_or_nil(result.legacy) or mmrl.ordered()
  local function set_dict(key, ...)
    local v = get(result, ...)
    if is_dict(v) then status[key] = v end
  end
  set_dict("user", "core", "user_results", "result", "legacy")
  set_dict("card", "card", "legacy")
  set_dict("quoted_status", "quoted_status_result", "result", "legacy")
  set_dict("retweeted_status", "legacy", "retweeted_status_result", "result", "legacy")

  if truthy(status.retweeted_status) then
    status.retweeted_status.user = dict_or_nil(get(status, "retweeted_status_result", "result", "core",
      "user_results", "result", "legacy")) or {}
  end

  local binding_values, any = mmrl.ordered(), false
  for _, bv in ipairs(list_of(get(status, "card", "binding_values"))) do
    if is_dict(bv) then
      binding_values[nn(bv.key) or "null"] = bv.value
      any = true
    end
  end
  if any then status.card.binding_values = binding_values end

  local views = mmrl.int_or_none(get(result, "views", "count"))
  if views ~= nil then status.view_count = views end
  return status
end

local function call_syndication_api(twid)
  mmrl.warn("Not all metadata or media is available via syndication endpoint", twid, { once = true })
  mmrl.report(twid .. ": Downloading syndication JSON")
  local url = mmrl.update_url_query("https://cdn.syndication.twimg.com/tweet-result", {
    { "id", twid }, { "token", syndication_token(twid) },
  })
  local r = mmrl.fetch(url, { headers = { ["User-Agent"] = "Googlebot" } })
  check_status(r, "Unable to download JSON metadata", twid)
  local status = mmrl.parse_json(r.body, twid)
  if not truthy(status) then
    mmrl.fail("Syndication endpoint returned empty JSON response", twid, { expected = false })
  end
  local media = {}
  local function add_details(owner)
    for _, detail in ipairs(list_of(get(owner, "mediaDetails"))) do
      if is_dict(detail) then
        local id
        for _, variant in ipairs(list_of(get(detail, "video_info", "variants"))) do
          local u = str(get(variant, "url"))
          local m = u and mmrl.re_search(MEDIA_ID_RE, u)
          if m then
            id = m[1]
            break
          end
        end
        detail.id_str = id or twid
        media[#media + 1] = detail
      end
    end
  end
  add_details(status)
  add_details(get(status, "quoted_tweet"))
  status.extended_entities = { media = media }
  return status
end

local function extract_status(twid)
  local api = selected_api()
  if api ~= "graphql" and api ~= "legacy" and api ~= "syndication" then
    mmrl.fail("'" .. tostring(api) .. "' is not a valid API selection", twid)
  end

  local status
  local ok, err = pcall(function()
    if is_logged_in() or api == "graphql" then
      status = graphql_to_legacy(get(call_api(GRAPHQL_ENDPOINT, twid, graphql_query(twid), true), "data"), twid)
    elseif api == "legacy" then
      status = call_api("statuses/show/" .. twid .. ".json", twid, {
        { "cards_platform", "Web-12" }, { "include_cards", "1" }, { "include_reply_count", "1" },
        { "include_user_entities", "0" }, { "tweet_mode", "extended" },
      }, false)
    end
  end)
  if not ok then
    if err ~= RateLimited then error(err, 0) end
    mmrl.warn("Rate-limit exceeded; falling back to syndication endpoint")
    status = call_syndication_api(twid)
  end

  if api == "syndication" then status = call_syndication_api(twid) end
  return dict_or_nil(get(status, "retweeted_status")) or dict_or_nil(status) or {}
end

-- ---- Formats ----

local function search_dimensions(f, url)
  local m = mmrl.re_search([[/(?P<width>\d+)x(?P<height>\d+)/]], url)
  if m then
    f.width = math.tointeger(tonumber(m.width))
    f.height = math.tointeger(tonumber(m.height))
  end
end

local function variant_formats(variant, video_id)
  local variant_url = nn(variant.url)
  if not truthy(variant_url) then return {}, {} end
  variant_url = tostring(variant_url)
  if variant_url:find(".m3u8", 1, true) then
    mmrl.report(video_id .. ": Downloading m3u8 information")
    local r = mmrl.fetch(variant_url, { fatal = false, note = "Failed to download m3u8 information", video_id = video_id })
    if not r then return {}, {} end
    local fmts, subs = mmrl.m3u8_formats(r.body, r.url, { id = "hls", ext = "mp4" })
    fmts = fmts or {}
    for _, f in ipairs(fmts) do
      if f.vcodec == "none" and f.bitrate_kbps == nil then
        local m = mmrl.re_match([[hls-[Aa]udio-(?P<bitrate>\d{4,})]], f.format_id or "")
        if m then f.bitrate_kbps = mmrl.int_or_none(m.bitrate, 1000) end
      end
    end
    return fmts, subs or {}
  end
  local bitrate = nn(variant.bitrate)
  if not truthy(bitrate) then bitrate = nn(variant.bit_rate) end
  local tbr = mmrl.int_or_none(bitrate, 1000)
  if tbr == 0 then tbr = nil end
  local f = { kind = "video", url = variant_url, format_id = mmrl.join_nonempty({ "http", tbr or false }), bitrate_kbps = tbr }
  search_dimensions(f, variant_url)
  return { f }, {}
end

local function merge_subtitles(into, subs)
  for _, lang in ipairs(mmrl.keys(subs or {})) do
    local list = into[lang] or {}
    for _, s in ipairs(subs[lang]) do list[#list + 1] = s end
    into[lang] = list
  end
end

-- A VMAP document's video variants and its media file, read with patterns where yt-dlp parses the XML.
local function vmap_formats(vmap_url, video_id)
  vmap_url = mmrl.url_or_none(vmap_url)
  if not vmap_url then return {}, {} end
  mmrl.report(video_id .. ": Downloading XML")
  local r = mmrl.fetch(vmap_url, { require_ok = true, note = "Unable to download XML", video_id = video_id })
  local doc = r.body
  -- The prefixes bound to Twitter's VMAP namespace.
  local prefixes = {}
  for _, m in ipairs(mmrl.re_findall([=[xmlns:([\w.-]+)\s*=\s*["']([^"']*)["']]=], doc)) do
    if m[2] == VMAP_NS then prefixes[m[1]] = true end
  end
  local formats, subtitles, urls = {}, mmrl.ordered(), {}
  for tm in mmrl.re_gmatch([[<([\w.-]+):videoVariant\b[^>]*>]], doc) do
    if prefixes[tm[1]] then
      local attrs = mmrl.extract_attributes((tm[0]:gsub("^<[%w._-]+:", "<")))
      if attrs.url ~= nil and attrs.url ~= mmrl.null then
        attrs.url = mmrl.urllib.unquote(attrs.url)
        urls[#urls + 1] = attrs.url
      end
      local fmts, subs = variant_formats(attrs, video_id)
      for _, f in ipairs(fmts) do formats[#formats + 1] = f end
      merge_subtitles(subtitles, subs)
    end
  end
  local media_file = mmrl.re_search([[<MediaFile\b[^>]*>(.*?)</MediaFile>]], doc, "s")
  local video_url
  if media_file then
    local text = media_file[1]
    local cdata = text:match("^%s*<!%[CDATA%[(.-)%]%]>%s*$")
    text = cdata or mmrl.html_unescape(text)
    video_url = text:match("^%s*(.-)%s*$")
  end
  local listed = false
  for _, u in ipairs(urls) do
    if u == video_url then listed = true end
  end
  if not listed then
    local fmts, subs = variant_formats({ url = video_url }, video_id)
    for _, f in ipairs(fmts) do formats[#formats + 1] = f end
    merge_subtitles(subtitles, subs)
  end
  return formats, subtitles
end

-- ---- The post ----

local function extract_from_video_info(media, twid)
  local media_id = mmrl.str_or_none(nn(media.id_str)) or mmrl.str_or_none(nn(media.id))
  mmrl.debug("Extracting from video info: " .. tostring(media_id))
  local formats, subtitles = {}, mmrl.ordered()
  for _, variant in ipairs(list_of(get(media, "video_info", "variants"))) do
    local fmts, subs = variant_formats(is_dict(variant) and variant or {}, twid)
    for _, f in ipairs(fmts) do formats[#formats + 1] = f end
    merge_subtitles(subtitles, subs)
  end

  local thumbnails = {}
  local media_url = nn(media.media_url_https)
  if not truthy(media_url) then media_url = nn(media.media_url) end
  if truthy(media_url) then
    local function add_thumbnail(name, size)
      size = dict_or_nil(size) or {}
      local w = nn(size.w)
      if not truthy(w) then w = nn(size.width) end
      local h = nn(size.h)
      if not truthy(h) then h = nn(size.height) end
      thumbnails[#thumbnails + 1] = {
        id = name, url = mmrl.update_url_query(media_url, { { "name", name } }),
        width = mmrl.int_or_none(w), height = mmrl.int_or_none(h),
      }
    end
    local sizes = dict_or_nil(media.sizes) or {}
    for _, name in ipairs(mmrl.keys(sizes)) do add_thumbnail(name, sizes[name]) end
    add_thumbnail("orig", truthy(media.original_info) and media.original_info or {})
  end

  return {
    id = media_id,
    media = formats,
    subtitles = subtitles,
    thumbnails = thumbnails,
    duration = mmrl.float_or_none(get(media, "video_info", "duration_millis"), 1000),
    -- yt-dlp ranks HLS formats first among equals, since the http ones carry no codecs.
    _format_sort_fields = { "res", "proto:m3u8", "br", "size" },
  }
end

local function extract_from_card_info(card, twid)
  local out = {}
  if not truthy(card) then return out end
  local name = tostring(nn(card.name))
  local card_name = name:match("([^:]*)$")
  mmrl.debug("Extracting from " .. card_name .. " card info: " .. (nn(card.url) ~= nil and tostring(card.url) or "None"))
  local binding_values = dict_or_nil(card.binding_values) or {}

  local function binding_value(k)
    local o = binding_values[k]
    if not truthy(o) or not is_dict(o) then return nil end
    local t = str(o.type)
    if not t then return nil end
    return nn(o[t:lower() .. "_value"])
  end

  if card_name == "player" then
    out[1] = { type = "url", url = binding_value("player_url"), ie = false }
  elseif card_name == "broadcast" then
    out[1] = { type = "url", url = binding_value("broadcast_url"), ie = "TwitterBroadcast" }
  elseif card_name == "audiospace" then
    out[1] = { type = "url", url = "https://twitter.com/i/spaces/" .. tostring(binding_value("id")), ie = "TwitterSpaces" }
  elseif card_name == "summary" then
    out[1] = { type = "url", url = binding_value("card_url"), ie = false }
  elseif card_name == "unified_card" then
    local unified = mmrl.parse_json(binding_value("unified_card"), twid)
    for _, m in ipairs(values(get(unified, "media_entities"))) do
      if is_dict(m) and m.type == "video" then out[#out + 1] = extract_from_video_info(m, twid) end
    end
  else
    -- amplify, promo_video_website, promo_video_convo, appplayer, video_direct_message, the polls, ...
    local is_amplify = card_name == "amplify"
    local vmap_url = is_amplify and binding_value("amplify_url_vmap") or binding_value("player_stream_url")
    local content_id = binding_value((is_amplify and card_name or "player") .. "_content_id")
    local formats, subtitles = vmap_formats(vmap_url, truthy(content_id) and tostring(content_id) or twid)
    local thumbnails = {}
    for _, suffix in ipairs({ "_small", "", "_large", "_x_large", "_original" }) do
      local image = binding_value("player_image" .. suffix)
      image = dict_or_nil(image) or {}
      local image_url = str(image.url)
      if image_url and image_url ~= "" and not image_url:find("/player-placeholder", 1, true) then
        thumbnails[#thumbnails + 1] = {
          id = suffix ~= "" and suffix:sub(2) or "medium", url = image_url,
          width = mmrl.int_or_none(nn(image.width)), height = mmrl.int_or_none(nn(image.height)),
        }
      end
    end
    out[1] = {
      media = formats, subtitles = subtitles, thumbnails = thumbnails,
      duration = mmrl.int_or_none(binding_value("content_duration_seconds")),
    }
  end
  return out
end

-- Python's str.replace("\n", " ") on the post's text, or nil.
local function post_text(status)
  for _, key in ipairs({ "full_text", "text" }) do
    local v = nn(status[key])
    if v ~= nil then
      if type(v) ~= "string" then return nil end
      return (v:gsub("\n", " "))
    end
  end
  return nil
end

local function merged(info, data, twid)
  local entry = shallow_copy(info)
  for k, v in pairs(data) do entry[k] = v end
  entry.display_id = twid
  return entry
end

local function extract(url)
  local m = mmrl.re_match(VALID, url)
  local twid, selected_index = m.id, nn(m.index)
  if selected_index == "" then selected_index = nil end
  local status = extract_status(twid)

  local description = post_text(status) or ""
  local title = mmrl.truncate_string((mmrl.re_sub([[\s+(https?://[^ ]+)]], "", description)), 72)
  local user = dict_or_nil(status.user) or {}
  local uploader = nn(user.name)
  if truthy(uploader) then title = tostring(uploader) .. " - " .. title end
  local uploader_id = nn(user.screen_name)

  local tags = {}
  for _, h in ipairs(list_of(get(status, "entities", "hashtags"))) do
    local t = get(h, "text")
    if t ~= nil then tags[#tags + 1] = t end
  end

  local info = mmrl.ordered()
  info.id = twid
  info.title = title
  info.description = description
  info.uploader = uploader
  info.timestamp = mmrl.unified_timestamp(str(status.created_at))
  info.channel_id = mmrl.str_or_none(nn(status.user_id_str))
  if not truthy(info.channel_id) then info.channel_id = mmrl.str_or_none(nn(user.id_str)) end
  info.uploader_id = uploader_id
  info.uploader_url = mmrl.format_field(uploader_id, nil, "https://twitter.com/%s")
  info.view_count = mmrl.int_or_none(nn(status.view_count))
  info.like_count = mmrl.int_or_none(nn(status.favorite_count))
  info.repost_count = mmrl.int_or_none(nn(status.retweet_count))
  info.comment_count = mmrl.int_or_none(nn(status.reply_count))
  info.age_limit = truthy(status.possibly_sensitive) and 18 or 0
  info.tags = setmetatable(tags, { __jsontype = "array" })

  -- The post's videos and those of the post it quotes, photos left out.
  local function media_of(s)
    return list_of(get(s, "extended_entities", "media"))
  end
  local videos = {}
  for _, s in ipairs({ status, dict_or_nil(status.quoted_status) or false }) do
    if s then
      for _, item in ipairs(media_of(s)) do
        if is_dict(item) and item.type ~= "photo" then videos[#videos + 1] = item end
      end
    end
  end

  local selected
  if mmrl.yes_playlist(twid, selected_index, { video_label = "URL-specified video number" }) then
    selected = {}
    for _, v in ipairs(videos) do selected[#selected + 1] = extract_from_video_info(v, twid) end
    for _, e in ipairs(extract_from_card_info(dict_or_nil(status.card), twid)) do selected[#selected + 1] = e end
  else
    -- traverse_obj's index, which counts from the end when it is below 0.
    local wanted = math.tointeger(tonumber(selected_index)) - 1
    local desired
    for _, s in ipairs({ status, dict_or_nil(status.quoted_status) or false }) do
      if s and not desired then
        local list = media_of(s)
        local i = wanted >= 0 and wanted + 1 or #list + wanted + 1
        if i >= 1 and is_dict(list[i]) then desired = list[i] end
      end
    end
    if not desired then
      mmrl.fail("Video #" .. selected_index .. " is unavailable", twid)
    elseif desired.type ~= "video" then
      mmrl.fail("Media #" .. selected_index .. " is not a video", twid)
    end
    -- yt-dlp compares the media's "id", which X's media carry as "id_str": nothing, unless the API gives it.
    for index, entry in ipairs(videos) do
      if nn(entry.id) == nn(desired.id) then
        if index == 1 then info._old_archive_ids = { "twitter " .. twid } end
        if #videos ~= 1 then info.title = info.title .. " #" .. index end
        break
      end
    end
    return merged(info, extract_from_video_info(desired, twid), twid)
  end

  local entries = {}
  for _, data in ipairs(selected) do entries[#entries + 1] = merged(info, data, twid) end
  if #entries == 0 then
    local expanded_url = mmrl.url_or_none(get(status, "entities", "urls", 0, "expanded_url"))
    if not expanded_url or expanded_url == url then
      mmrl.raise_no_formats("No video could be found in this tweet", nil, { temp_id = twid })
      info.media = {}
      return info
    end
    return { type = "url", url = expanded_url, ie = false }
  end

  entries[1]._old_archive_ids = { "twitter " .. twid }
  if #entries == 1 then return entries[1] end
  for index, entry in ipairs(entries) do
    entry.title = tostring(entry.title) .. " #" .. index
  end
  local playlist = shallow_copy(info)
  playlist.type = "playlist"
  playlist.entries = entries
  return playlist
end

-- ---- t.co links ----

-- ---- Card links: i/cards/tfw/v1/<id> and i/videos/<id> lead to the post ----

local CARD_VALID = BASE_REGEX .. [[i/(?:cards/tfw/v1|videos(?:/tweet)?)/(?P<id>\d+)]]

local function extract_card(url)
  local status_id = mmrl.re_match(CARD_VALID, url).id
  return { type = "url", url = "https://twitter.com/statuses/" .. status_id, ie = "Twitter", id = status_id }
end

-- ---- Amplify pages on amp.twimg.com ----

local AMPLIFY_VALID = [[https?://amp\.twimg\.com/v/(?P<id>[0-9a-f\-]{36})]]

local function extract_amplify(url)
  local video_id = mmrl.re_match(AMPLIFY_VALID, url).id
  mmrl.report(video_id .. ": Downloading webpage")
  local webpage = mmrl.fetch(url, { require_ok = true, note = "Unable to download webpage", video_id = video_id }).body
  local vmap_url = mmrl.html_search_meta("twitter:amplify:vmap", webpage, "vmap url")
  local formats = vmap_formats(vmap_url, video_id)

  local function dimension(target)
    local w = mmrl.int_or_none(mmrl.html_search_meta("twitter:" .. target .. ":width", webpage))
    local h = mmrl.int_or_none(mmrl.html_search_meta("twitter:" .. target .. ":height", webpage))
    return w, h
  end

  local thumbnails = {}
  local thumbnail = mmrl.html_search_meta("twitter:image:src", webpage, "thumbnail")
  if truthy(thumbnail) then
    local w, h = dimension("image")
    thumbnails[1] = { url = thumbnail, width = w, height = h }
  end
  -- yt-dlp sizes the first format from the player's size; with no format it stops on an IndexError.
  if not formats[1] then mmrl.fail("No video formats found", video_id, { expected = false }) end
  local w, h = dimension("player")
  formats[1].width, formats[1].height = w, h
  return { id = video_id, title = "Twitter Video", media = formats, thumbnails = thumbnails }
end

-- ---- Live broadcasts ----

local BROADCAST_VALID = BASE_REGEX .. [[i/broadcasts/(?P<id>\w+)]]
local BROADCAST_STATUS = {
  notstarted = "is_upcoming", prepublished = "is_upcoming", running = "is_live",
  canceled = "was_live", ended = "was_live", timedout = "was_live",
}

local function lower_or_nil(v)
  v = str(v)
  return v and v:lower()
end

-- live_video_stream/status/<key>: the stream's address, from noRedirectPlaybackUrl or location.
local function stream_source(media_key, video_id)
  local stream = call_api("live_video_stream/status/" .. media_key, video_id)
  local source = get(stream, "source")
  for _, key in ipairs({ "noRedirectPlaybackUrl", "location" }) do
    local u = mmrl.url_or_none(str(get(source, key)))
    if u then return u end
  end
  return nil
end

local function nonempty(v)
  if v == nil or v == "" then return nil end
  return v
end

local function extract_broadcast(url)
  local data
  url, data = mmrl.unsmuggle_url(url, {})
  local display_id = mmrl.re_match(BROADCAST_VALID, url).id
  local graphql = call_graphql_api("0THBwNgta8LrS-cno61adw/BroadcastQuery", display_id,
    { { "variables", json(ordered({ { "id", display_id } })) } })
  local broadcast = dict_or_nil(get(graphql, "broadcast"))

  local broadcast_id = str(get(broadcast, "broadcast_id"))
  local live_status = BROADCAST_STATUS[lower_or_nil(get(broadcast, "state")) or ""]
  if not broadcast_id or (live_status == "was_live" and get(broadcast, "available_for_replay") ~= true) then
    mmrl.fail("This broadcast is no longer available", display_id)
  end

  local release_timestamp = mmrl.int_or_none(nn(get(broadcast, "scheduled_start_time")), 1000)
  if live_status == "is_upcoming" then
    local msg
    if release_timestamp ~= nil then
      msg = "This broadcast is scheduled to start at " .. mmrl.local_strftime(release_timestamp, "%Y-%m-%d %H:%M:%S %Z")
    else
      msg = "This broadcast has not yet started"
    end
    mmrl.raise_no_formats(msg, nil, { temp_id = broadcast_id })
    return { id = broadcast_id, live_status = live_status, release_timestamp = release_timestamp, media = {} }
  end

  local media_key = nonempty(str(get(broadcast, "media_key")))
  if not media_key then mmrl.fail("Unable to extract media key", broadcast_id, { expected = false }) end
  local m3u8_url = stream_source(media_key, broadcast_id)
  if m3u8_url and m3u8_url:find("/live_video_stream/geoblocked/", 1, true) then
    mmrl.geo_restricted("This video is not available from your location due to geo restriction", broadcast_id)
  end

  local types = mmrl.parse_qs(m3u8_url).type
  local m3u8_id = types and types[#types] or nil
  mmrl.report(broadcast_id .. ": Downloading m3u8 information")
  local r = mmrl.fetch(m3u8_url, { require_ok = true, note = "Failed to download m3u8 information", video_id = broadcast_id })
  local formats = mmrl.m3u8_formats(r.body, r.url, { id = m3u8_id, ext = "mp4" }) or {}
  if #formats == 1 then
    for _, key in ipairs({ "height", "width" }) do
      if not truthy(formats[1][key]) then formats[1][key] = mmrl.int_or_none(nn(get(broadcast, key))) end
    end
  end

  local info = {
    id = broadcast_id,
    display_id = data.display_id or display_id,
    media = formats,
    live_status = live_status,
    release_timestamp = release_timestamp,
  }
  local core = get(broadcast, "user_results", "result", "core")
  local name = str(get(core, "name"))
  if name then
    name = mmrl.clean_html(name)
    info.title = mmrl.join_nonempty({ name, "X Broadcast" }, { delim = " - " })
    info.uploader = nonempty(name)
  end
  local screen_name = str(get(core, "screen_name"))
  info.uploader_id = nonempty(screen_name)
  if screen_name then info.uploader_url = mmrl.urljoin("https://x.com/", screen_name) end
  local status = str(get(broadcast, "status"))
  if status then info.title = nonempty(mmrl.clean_html(status)) or info.title end
  info.concurrent_view_count = mmrl.int_or_none(nn(get(broadcast, "total_watching")))
  local thumbnails = {}
  for _, key in ipairs({ "image_url_small", "image_url_medium", "image_url" }) do
    local v = get(broadcast, key)
    if v ~= nil then
      local u = mmrl.url_or_none(str(v))
      if u then thumbnails[#thumbnails + 1] = { url = u } end
    end
  end
  if #thumbnails > 0 then info.thumbnails = thumbnails end
  info.timestamp = mmrl.int_or_none(nn(get(broadcast, "start_time")), 1000)
  info.view_count = mmrl.int_or_none(nn(get(broadcast, "total_watched")))
  return info
end

-- ---- Events: a timeline of posts, or one broadcast ----

local EVENT_VALID = BASE_REGEX .. [[i/events/(?P<id>\d+)]]

local function extract_event(url)
  local event_id = mmrl.re_match(EVENT_VALID, url).id
  local timeline = call_api("live_event/1/" .. event_id .. "/timeline.json", event_id)
  local objects = dict_or_nil(get(timeline, "twitter_objects"))

  local tweet_ids = {}
  for _, tweet in ipairs(values(get(objects, "tweets"))) do
    local id = str(get(tweet, "id_str"))
    if id then tweet_ids[#tweet_ids + 1] = id end
  end
  if #tweet_ids > 0 then
    local title = str(get(objects, "live_events", event_id, "title"))
    if title then title = nonempty(mmrl.clean_html(title)) end
    local entries = {}
    for _, id in ipairs(tweet_ids) do
      entries[#entries + 1] = { type = "url", url = "https://x.com/i/web/status/" .. id, ie = "Twitter" }
    end
    return { type = "playlist", id = event_id, title = title, entries = entries }
  end

  local broadcast_id
  for _, b in ipairs(values(get(objects, "broadcasts"))) do
    broadcast_id = str(get(b, "id")) or str(get(b, "broadcast_id"))
    if broadcast_id then break end
  end
  if not broadcast_id then mmrl.fail("Unable to extract broadcast ID", event_id, { expected = false }) end
  return {
    type = "url",
    url = mmrl.smuggle_url("https://x.com/i/broadcasts/" .. broadcast_id, { display_id = event_id }),
    ie = "TwitterBroadcast",
  }
end

-- ---- Spaces ----

local SPACES_VALID = BASE_REGEX .. [[i/spaces/(?P<id>[0-9a-zA-Z]{13,})]]
local SPACE_STATUS = { notstarted = "is_upcoming", ended = "was_live", running = "is_live", timedout = "post_live" }

local function spaces_query(space_id)
  local variables = ordered({
    { "id", space_id }, { "isMetatagsQuery", true }, { "withDownvotePerspective", false },
    { "withReactionsMetadata", false }, { "withReactionsPerspective", false }, { "withReplays", true },
    { "withSuperFollowsUserFields", true }, { "withSuperFollowsTweetFields", true },
  })
  local features = ordered({
    { "dont_mention_me_view_api_enabled", true }, { "interactive_text_enabled", true },
    { "responsive_web_edit_tweet_api_enabled", true }, { "responsive_web_enhance_cards_enabled", true },
    { "responsive_web_uc_gql_enabled", true }, { "spaces_2022_h2_clipping", true },
    { "spaces_2022_h2_spaces_communities", false }, { "standardized_nudges_misinfo", true },
    { "tweet_with_visibility_results_prefer_gql_limited_actions_policy_enabled", false },
    { "vibe_api_enabled", true },
  })
  return { { "variables", json(variables) }, { "features", json(features) } }
end

local function extract_spaces(url)
  local space_id = mmrl.re_match(SPACES_VALID, url).id
  local space_data = get(call_graphql_api("zm3JmUpYWDXIUsf_33-ZrA/AudioSpaceById", space_id, spaces_query(space_id)),
    "audioSpace")
  if not truthy(space_data) then mmrl.fail("Twitter Space not found", space_id) end

  local metadata = dict_or_nil(get(space_data, "metadata")) or {}
  local live_status = SPACE_STATUS[lower_or_nil(metadata.state) or ""]
  local is_live = live_status == "is_live"

  local formats = {}
  local headers = { Referer = "https://twitter.com/" }
  local media_key = str(nn(metadata.media_key))
  if live_status == "is_upcoming" then
    mmrl.raise_no_formats("Twitter Space not started yet", nil, { temp_id = space_id })
  elseif not is_live and not truthy(nn(metadata.is_space_available_for_replay)) then
    mmrl.raise_no_formats("Twitter Space ended and replay is disabled", nil, { temp_id = space_id })
  elseif truthy(media_key) then
    local source = stream_source(media_key, media_key)
    local is_audio_space = source ~= nil and source:find("audio-space", 1, true) ~= nil
    if source then
      mmrl.report(media_key .. ": Downloading m3u8 information")
      local r = mmrl.fetch(source, { headers = headers, fatal = false, note = "Failed to download m3u8 information",
        video_id = media_key })
      if r then
        formats = mmrl.m3u8_formats(r.body, r.url, { ext = is_audio_space and "m4a" or "mp4", live = is_live }) or {}
      end
    end
    if is_audio_space then
      for _, f in ipairs(formats) do
        -- yt-dlp has ffmpeg download these: its own HLS downloader cannot read some audio-only Spaces.
        f.protocol_name = "m3u8"
        f.kind = "audio"
        f.vcodec, f.acodec = "none", "aac"
        if not is_live then f.container = "m4a_dash" end
      end
    end
  end

  local names = {}
  for _, s in ipairs(list_of(get(space_data, "participants", "speakers"))) do
    local n = get(s, "display_name")
    if n ~= nil then names[#names + 1] = tostring(n) end
  end
  local participants = table.concat(names, ", ")
  if participants == "" then participants = "nobody yet" end

  if not formats[1] and live_status == "post_live" then
    mmrl.raise_no_formats("Twitter Space ended but not downloadable yet", nil, { temp_id = space_id })
  end

  local info = {
    id = space_id,
    description = "Twitter Space participated by " .. participants,
    media = formats,
    http_headers = headers,
    live_status = live_status,
    title = str(metadata.title),
    timestamp = mmrl.int_or_none(nn(metadata.created_at), 1000),
  }
  for _, key in ipairs({ "started_at", "scheduled_start" }) do
    local t = mmrl.int_or_none(nn(metadata[key]), 1000)
    if t ~= nil then
      info.release_timestamp = t
      break
    end
  end
  local creator = get(metadata, "creator_results", "result")
  info.uploader = str(get(creator, "core", "name"))
  info.uploader_id = mmrl.str_or_none(nn(get(creator, "core", "screen_name")))
  local avatar = str(get(creator, "avatar", "image_url"))
  if avatar then info.thumbnail = mmrl.url_or_none((avatar:gsub("_normal", "_400x400"))) end
  return info
end

local SHORT_VALID = [[https?://t\.co/(?P<id>[^?#]+)|tco:(?P<eid>[^?#]+)]]
local UNSAFE_LINK = "https://twitter.com/safety/unsafe_link_warning?unsafe_link="

local function extract_short(url)
  local m = mmrl.re_match(SHORT_VALID, url)
  local eid, shortcode = nn(m.eid), nn(m.id)
  if eid and eid ~= "" then
    shortcode = eid
    url = "https://t.co/" .. shortcode
  end
  mmrl.report(shortcode .. ": Downloading webpage")
  local r = mmrl.fetch(url, { headers = { ["User-Agent"] = "curl" }, require_ok = true,
    note = "Unable to download webpage", video_id = shortcode })
  local new_url = r.url
  if new_url:sub(1, #UNSAFE_LINK) == UNSAFE_LINK then
    -- str.replace: every copy of the warning page's address goes.
    new_url = new_url:gsub(UNSAFE_LINK:gsub("%p", "%%%0"), "")
  end
  return { type = "url", url = new_url, ie = false }
end

if VARIANT == "twitter:card" then
  return { name = "twitter:card", key = "TwitterCard", hosts = HOSTS, urls = { CARD_VALID }, extract = extract_card }
elseif VARIANT == "twitter:amplify" then
  return { name = "twitter:amplify", key = "TwitterAmplify", hosts = { "amp.twimg.com" }, urls = { AMPLIFY_VALID },
    extract = extract_amplify }
elseif VARIANT == "twitter:broadcast" then
  return { name = "twitter:broadcast", key = "TwitterBroadcast", hosts = HOSTS, urls = { BROADCAST_VALID },
    extract = extract_broadcast }
elseif VARIANT == "twitter:event" then
  return { name = "twitter:event", key = "TwitterEvent", hosts = HOSTS, urls = { EVENT_VALID }, extract = extract_event }
elseif VARIANT == "twitter:spaces" then
  return { name = "twitter:spaces", key = "TwitterSpaces", hosts = HOSTS, urls = { SPACES_VALID },
    extract = extract_spaces }
end

if VARIANT == "twitter:shortener" then
  return {
    name = "twitter:shortener",
    key = "TwitterShortener",
    hosts = { "t.co" },
    schemes = { "tco" },
    urls = { SHORT_VALID },
    extract = extract_short,
  }
end

return {
  name = "twitter",
  key = "Twitter",
  hosts = HOSTS,
  urls = { VALID },
  variants = { "twitter:card", "twitter:amplify", "twitter:broadcast", "twitter:event", "twitter:spaces",
    "twitter:shortener" },
  extract = extract,
}
