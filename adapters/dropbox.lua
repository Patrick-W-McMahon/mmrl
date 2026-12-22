-- Dropbox (dropbox.com): shared video files, as yt-dlp's DropboxIE reads them. The page
-- carries its data as base64 blobs passed to registerStreamedPrefetch; one of them names the
-- HLS stream, and a file that may be downloaded also gets its original as a format.

local VALID = [[https?://(?:www\.)?dropbox\.com/(?:(?:e/)?scl/f[io]|sh?)/(?P<id>\w+)]]

-- Python's bytes.decode("utf-8", "ignore"): well-formed UTF-8 is kept and every byte of a
-- broken sequence is dropped.
local function utf8_ignore(s)
  local out, i, n = {}, 1, #s
  while i <= n do
    local c = s:byte(i)
    local len, lo, hi = 0, 0x80, 0xBF
    if c < 0x80 then
      len = 1
    elseif c >= 0xC2 and c <= 0xDF then
      len = 2
    elseif c >= 0xE0 and c <= 0xEF then
      len = 3
      if c == 0xE0 then lo = 0xA0 elseif c == 0xED then hi = 0x9F end
    elseif c >= 0xF0 and c <= 0xF4 then
      len = 4
      if c == 0xF0 then lo = 0x90 elseif c == 0xF4 then hi = 0x8F end
    end
    if len == 0 then
      i = i + 1
    else
      -- Count the continuation bytes that fit; the second byte has its own range.
      local good = 1
      for k = 1, len - 1 do
        local b = s:byte(i + k)
        local blo, bhi = 0x80, 0xBF
        if k == 1 then blo, bhi = lo, hi end
        if not b or b < blo or b > bhi then break end
        good = good + 1
      end
      if good == len then out[#out + 1] = s:sub(i, i + len - 1) end
      i = i + good
    end
  end
  return table.concat(out)
end

-- The decoded blobs, last first.
local function decoded_parts(webpage)
  local found = mmrl.re_findall([[registerStreamedPrefetch\s*\(\s*"[\w/+=]+"\s*,\s*"([\w/+=]+)"]], webpage)
  local parts = {}
  for k = #found, 1, -1 do
    parts[#parts + 1] = utf8_ignore(mmrl.b64decode(found[k]))
  end
  return parts
end

local function download_webpage(url, video_id)
  mmrl.report(video_id .. ": Downloading webpage")
  return mmrl.fetch(url, { require_ok = true, note = "Unable to download webpage", video_id = video_id }).body
end

-- Python's os.path.splitext(name)[0]: a leading run of dots is not an extension.
local function strip_ext(name)
  local lead = name:match("^%.*")
  local rest = name:sub(#lead + 1)
  local stem = rest:match("^(.*)%.[^.]*$")
  if stem then return lead .. stem end
  return name
end

local function submit_password(url, video_id, content_id)
  local password = mmrl.video_password()
  if password == nil then
    mmrl.fail("Password protected video, use --video-password <password>", video_id)
  end
  local token = mmrl.get_cookies("https://www.dropbox.com").t
  if token == nil then
    mmrl.fail("No t cookie from Dropbox, which the password form needs", video_id, { expected = false })
  end
  mmrl.report(video_id .. ": POSTing video password")
  local r = mmrl.fetch("https://www.dropbox.com/sm/auth", {
    method = "POST",
    headers = { ["Content-Type"] = "application/x-www-form-urlencoded" },
    body = mmrl.urllib.urlencode({
      { "is_xhr", "true" },
      { "t", token },
      { "content_id", content_id },
      { "password", password },
      { "url", mmrl.update_url(url, { scheme = "", netloc = "" }) },
    }),
    require_ok = true, note = "Unable to download JSON metadata", video_id = video_id,
  })
  local response = mmrl.parse_json(r.body, video_id)
  if type(response) ~= "table" or response.status ~= "authed" then
    mmrl.fail("Invalid password", video_id)
  end
end

return {
  name = "Dropbox",
  hosts = { "dropbox.com", "www.dropbox.com" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local video_id = m.id

    local webpage = download_webpage(url, video_id)
    local title = strip_ext(mmrl.urllib.unquote(mmrl.url_basename(url)))

    local content_id
    for _, part in ipairs(decoded_parts(webpage)) do
      if part:find("/sm/password", 1, true) then
        content_id = mmrl.search_regex([[content_id=([\w.+=/-]+)]], part, "content ID", { default = false })
        if not content_id then
          mmrl.fail("Unable to extract content ID", video_id, { expected = false })
        end
        break
      end
    end
    if content_id then
      submit_password(url, video_id, content_id)
      webpage = download_webpage(url, video_id)
    end

    local formats, subtitles = {}, {}
    local has_anonymous_download = false
    local thumbnail
    for _, part in ipairs(decoded_parts(webpage)) do
      if not has_anonymous_download then
        has_anonymous_download = mmrl.search_regex([[(anonymous:\tanonymous)]], part, "anonymous",
          { default = false }) and true or false
      end
      local transcode_url = mmrl.search_regex([[\n.?(https://[^\x03\x08\x12\n]+\.m3u8)]], part,
        "transcode url", { default = mmrl.null })
      if transcode_url ~= mmrl.null and transcode_url ~= nil then
        mmrl.report(video_id .. ": Downloading m3u8 information")
        local r = mmrl.fetch(transcode_url, {
          require_ok = true, note = "Failed to download m3u8 information", video_id = video_id,
        })
        local media, subs = mmrl.m3u8_formats(r.body, r.url, { ext = "mp4" })
        formats, subtitles = media or {}, subs or {}
        thumbnail = mmrl.search_regex([[(https://www\.dropbox\.com/temp_thumb_from_token/[\w/?&=]+)]], part,
          "thumbnail", { default = mmrl.null })
        if thumbnail == mmrl.null then thumbnail = nil end
        break
      end
    end

    -- Downloads are on, so the original file can be had too.
    if has_anonymous_download then
      formats[#formats + 1] = {
        kind = "video",
        url = mmrl.update_url_query(url, { { "dl", "1" } }),
        format_id = "original",
        format_note = "Original",
        quality = 1,
      }
    end

    return {
      id = video_id,
      title = title,
      media = formats,
      subtitles = subtitles,
      thumbnail = thumbnail,
    }
  end,
}
