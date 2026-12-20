-- Odysee and LBRY videos, audio and live streams (odysee.com/@channel/name, lbry.tv/name:id and the
-- $/embed/ and $/download/ links), as yt-dlp's LBRYIE reads them from the LBRY API proxy.

local NAME = "lbry"
local BASE = [=[(?:https?://(?:www\.)?(?:lbry\.tv|odysee\.com)/|lbry://)]=]
local CLAIM_ID = [=[[0-9a-f]{1,40}]=]
local OPT_CLAIM_ID = [=[[^$@:/?#&]+(?:[:#]]=] .. CLAIM_ID .. ")?"
local HOSTS = { "lbry.tv", "www.lbry.tv", "odysee.com", "www.odysee.com" }
local SUPPORTED = { video = true, audio = true }
local PAGE_SIZE = 50

local function is_table(v) return type(v) == "table" and v ~= mmrl.null end
local function str(v) if type(v) == "string" then return v end end
local function get(t, ...)
  for _, k in ipairs({ ... }) do
    if not is_table(t) then return nil end
    t = t[k]
  end
  if t == mmrl.null then return nil end
  return t
end

-- Python's truth: nil, false, "", 0 and empty tables are false.
local function truthy(v)
  if v == nil or v == false or v == mmrl.null or v == "" or v == 0 then return false end
  if type(v) == "table" then return next(v) ~= nil end
  return true
end

-- Python's f"{v}" for a value from JSON.
local function pystr(v)
  if v == nil or v == mmrl.null then return "None" end
  return mmrl.str_or_none(v)
end

-- A table that json_encode writes in the order its keys are set, from a list of pairs.
local function obj(pairs_list)
  local t = mmrl.ordered()
  for _, p in ipairs(pairs_list) do
    if p[2] ~= nil then t[p[1]] = p[2] end
  end
  return t
end

-- yt-dlp's LBRYBaseIE._call_api_proxy: one JSON-RPC call to the API proxy, with the sign-in token
-- from Odysee's auth_token cookie when there is one.
local function call_api(method, display_id, params, resource, error_id)
  local headers = { ["Content-Type"] = "application/json-rpc" }
  local token = mmrl.get_cookies("https://odysee.com")["auth_token"]
  if token then headers["x-lbry-auth-token"] = token end
  mmrl.report(display_id .. ": Downloading " .. resource .. " JSON metadata")
  local r = mmrl.fetch("https://api.lbry.tv/api/v1/proxy", {
    method = "POST", body = mmrl.json_encode(obj({ { "method", method }, { "params", params } })), headers = headers,
    require_ok = true, note = "Unable to download JSON metadata", video_id = display_id,
  })
  local response = mmrl.json_decode(r.body)
  local err = get(response, "error")
  if truthy(err) then
    mmrl.fail(NAME .. " said: " .. pystr(get(err, "code")) .. " - " .. pystr(get(err, "message")), error_id)
  end
  return get(response, "result")
end

-- _permanent_url: the claim's own address on the site the link came from.
local function permanent_url(url, claim_name, claim_id)
  local base = url:gsub("^lbry://", "https://lbry.tv/")
  return mmrl.urljoin(base, "/" .. claim_name .. ":" .. claim_id)
end

-- _parse_stream: the fields a claim gives.
local function parse_stream(stream, url)
  local value = get(stream, "value")
  local stream_type = str(get(value, "stream_type"))
  local tags
  if is_table(get(value, "tags")) then
    tags = {}
    for _, t in ipairs(get(value, "tags")) do
      if truthy(t) then tags[#tags + 1] = t end
    end
  end
  local info = {
    title = str(get(value, "title")),
    thumbnail = mmrl.url_or_none(get(value, "thumbnail", "url")),
    description = str(get(value, "description")),
    license = str(get(value, "license")),
    timestamp = mmrl.int_or_none(get(stream, "timestamp")),
    release_timestamp = mmrl.int_or_none(get(value, "release_time")),
    tags = tags,
    duration = stream_type and mmrl.int_or_none(get(value, stream_type, "duration")) or nil,
    channel = str(get(stream, "signing_channel", "value", "title")),
    channel_id = str(get(stream, "signing_channel", "claim_id")),
    uploader_id = str(get(stream, "signing_channel", "name")),
  }
  if truthy(info.uploader_id) and truthy(info.channel_id) then
    info.channel_url = permanent_url(url, info.uploader_id, info.channel_id)
  end
  return info
end

local VALID = BASE .. [[(?:\$/(?:download|embed)/)?(?P<id>[^$@:/?#]+/]] .. CLAIM_ID .. [[|(?:@]] .. OPT_CLAIM_ID ..
  [[/)?]] .. OPT_CLAIM_ID .. ")"
local REFERER = "https://odysee.com/"

-- urlhandle_detect_ext: the extension the response names, from Content-Disposition, the
-- x-amz-meta headers or the content type. With no content type it is not "m3u8".
local function disposition_filename(value)
  if type(value) ~= "string" then return nil end
  local name
  for part in (value .. ";"):gmatch("([^;]*);") do
    local key, v = part:match("^%s*([^=%s]+)%s*=%s*(.-)%s*$")
    if key then
      local lower = key:lower()
      if lower == "filename*" then
        local enc = v:match("^[^']*'[^']*'(.*)$")
        if enc then return mmrl.urllib.unquote(enc) end
      elseif lower == "filename" and not name then
        name = v:match('^"(.*)"$') or v
      end
    end
  end
  return name
end

local function detect_ext(r)
  local h = r.headers or {}
  local function ext_of(v)
    if type(v) ~= "string" then return nil end
    local e = mmrl.determine_ext(v, "")
    if e ~= "" then return e end
  end
  return ext_of(disposition_filename(h["content-disposition"])) or ext_of(h["x-amz-meta-name"])
    or h["x-amz-meta-file-type"] or (h["content-type"] and mmrl.mimetype2ext(h["content-type"]))
end

local function extract(url)
  local display_id = mmrl.re_match(VALID, url).id
  local error_id = display_id
  if display_id:sub(1, 1) == "@" then
    display_id = display_id:gsub(":", "#")
  else
    display_id = display_id:gsub("/", ":")
  end
  display_id = mmrl.urllib.unquote(display_id)
  local uri = "lbry://" .. display_id
  local result = get(call_api("resolve", display_id, obj({ { "urls", uri } }), "stream", error_id), uri)
  if not is_table(result) then mmrl.fail("Unable to resolve " .. uri, error_id, { expected = false }) end
  local headers = { Referer = REFERER }

  local formats = {}
  local value = get(result, "value")
  local stream_type = str(get(value, "stream_type"))
  local claim_id, is_live, final_url

  if stream_type and SUPPORTED[stream_type] then
    claim_id, is_live = result.claim_id, false
    local qs = mmrl.parse_qs(url)
    local params = obj({ { "uri", uri } })
    if qs.signature and qs.signature[1] then params.signature = qs.signature[1] end
    if qs.signature_ts and qs.signature_ts[1] then params.signature_ts = qs.signature_ts[1] end
    local streaming_url = get(call_api("get", claim_id, params, "streaming url", error_id), "streaming_url")

    -- A GET of the v3 API gives the original file, when there is one.
    local direct_url = mmrl.re_sub([[/api/v\d+/]], "/api/v3/", streaming_url)
    mmrl.report(display_id .. ": Checking for original quality")
    local r = mmrl.fetch(direct_url, { headers = headers, fatal = false, video_id = display_id, max_bytes = 1, truncate = true })
    if r and detect_ext(r) ~= "m3u8" then
      local source = get(value, "source")
      -- ('source', (('name', {determine_ext}), ('media_type', {mimetype2ext}))): determine_ext of a
      -- missing name is "unknown_video", so the media type counts only for a name that is not text.
      local ext
      local name = get(source, "name")
      if is_table(source) and (name == nil or type(name) == "string") then ext = mmrl.determine_ext(name) end
      if ext == nil then
        local media_type = get(source, "media_type")
        if media_type ~= nil then ext = mmrl.mimetype2ext(media_type) end
      end
      formats[#formats + 1] = {
        kind = stream_type == "audio" and "audio" or "video",
        url = direct_url,
        format_id = "original",
        quality = 1,
        ext = ext,
        filesize = mmrl.int_or_none(get(source, "size")),
        width = mmrl.int_or_none(get(value, "video", "width")),
        height = mmrl.int_or_none(get(value, "video", "height")),
        vcodec = stream_type == "audio" and "none" or nil,
      }
    end

    -- A HEAD of the streaming URL redirects to the HLS playlist, when there is one.
    mmrl.report(display_id .. ": Downloading streaming redirect url info")
    local h = mmrl.fetch(streaming_url, { method = "HEAD", headers = headers, fatal = false, video_id = display_id })
    if h then final_url = h.url end
  elseif get(result, "value_type") == "stream" and stream_type ~= "binary" then
    claim_id, is_live = get(result, "signing_channel", "claim_id"), true
    mmrl.report(claim_id .. ": Downloading livestream JSON metadata")
    local r = mmrl.fetch("https://api.odysee.live/livestream/is_live?channel_claim_id=" .. mmrl.urllib.quote(claim_id), {
      require_ok = true, note = "Unable to download JSON metadata", video_id = claim_id,
    })
    local live_data = get(mmrl.json_decode(r.body), "data")
    final_url = get(live_data, "VideoURL")
    -- An upcoming stream may still give a VideoURL.
    if not truthy(get(live_data, "Live")) then
      final_url = nil
      mmrl.raise_no_formats("This stream is not live", claim_id)
    end
  else
    mmrl.unsupported(url)
  end

  if type(final_url) == "string" and mmrl.determine_ext(final_url) == "m3u8" then
    mmrl.report(display_id .. ": Downloading m3u8 information")
    local r = mmrl.fetch(final_url, {
      headers = headers, require_ok = true, note = "Failed to download m3u8 information", video_id = display_id,
    })
    local hls = mmrl.m3u8_formats(r.body, r.url, { id = "hls", ext = "mp4", live = is_live })
    for _, f in ipairs(hls or {}) do formats[#formats + 1] = f end
  end

  local info = parse_stream(result, url)
  info.id = claim_id
  info.media = formats
  info.is_live = is_live
  info.http_headers = headers
  return info
end

return {
  name = NAME,
  key = "LBRY",
  hosts = HOSTS,
  urls = { VALID },
  extract = extract,
}
