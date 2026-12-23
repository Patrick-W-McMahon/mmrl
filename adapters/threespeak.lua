-- 3Speak videos (3speak.tv/watch?v=<author>/<permlink>): the HLS playlists from the page and from IPFS, and the
-- original file, with what the page's escaped JSON says of the video, as yt-dlp's ThreeSpeakIE reads them.

local VALID = { [[https?://(?:www\.)?3speak\.tv/watch\?v\=[^/]+/(?P<id>[^/$&#?]+)]] }

local function is_dict(x) return type(x) == "table" and x ~= mmrl.null and (next(x) == nil or #x == 0) end

local function nonnull(v) if v == mmrl.null then return nil end return v end

-- Python's obj[k] on JSON: a KeyError becomes yt-dlp's extractor error for `id`, or with no id the bare KeyError.
local function key(obj, k, id)
  if not is_dict(obj) or obj[k] == nil then
    if id == nil then mmrl.fail("'" .. k .. "'", nil, { bare = true }) end
    -- The link has no id group, so yt-dlp's error names no id (`id` false).
    mmrl.fail((id and (id .. ": ") or "") .. "An extractor error has occurred. (caused by KeyError('" .. k .. "'))", nil,
      { expected = false, bare = true })
  end
  return obj[k]
end

local function get(obj, k) if not is_dict(obj) then return nil end return nonnull(obj[k]) end

local function str(v) if type(v) == "string" then return v end return nil end


local function py_str(v)
  if v == mmrl.null then return "None" end
  if v == true then return "True" end
  if v == false then return "False" end
  if math.type(v) == "integer" then return tostring(v) end
  if type(v) == "number" then return mmrl.str_or_none(v) end
  if type(v) == "table" then return nil end
  return tostring(v)
end

local function is_list(x) return type(x) == "table" and x ~= mmrl.null and (next(x) == nil or #x > 0) end

-- _extract_m3u8_formats_and_subtitles: the HLS playlist's formats and subtitles. `fatal` false keeps going without them.
local function m3u8(url, id, opts)
  opts = opts or {}
  mmrl.report(id .. ": Downloading m3u8 information")
  local r = mmrl.fetch(url, { require_ok = true, fatal = opts.fatal, note = "Failed to download m3u8 information", video_id = id })
  if not r then return {}, nil end
  local media, subs = mmrl.m3u8_formats(r.body, r.url, { ext = not opts.no_ext and "mp4" or nil, id = opts.id })
  return media or {}, subs
end

-- Python's `a or b` on JSON values.
local function truthy(v)
  if v == nil or v == mmrl.null or v == false or v == 0 or v == "" then return false end
  if type(v) == "table" and next(v) == nil then return false end
  return true
end

-- _merge_subtitles: each language's tracks after the ones already there.
local function merge_subs(target, subs)
  for _, lang in ipairs(subs and mmrl.keys(subs) or {}) do
    local have = target[lang] or {}
    for _, t in ipairs(subs[lang]) do have[#have + 1] = t end
    target[lang] = have
  end
end

-- try_get(obj, lambda x: x[a][b]...): the value down that path, or nothing where a step fails.
local function path(obj, ...)
  for _, k in ipairs({ ... }) do
    if math.type(k) == "integer" then
      if type(obj) == "string" then
        -- Python indexes a string by character.
        obj = utf8.len(obj) and utf8.len(obj) >= k + 1 and string.sub(obj, utf8.offset(obj, k + 1), utf8.offset(obj, k + 2) - 1) or nil
      elseif is_list(obj) and #obj > 0 then
        obj = nonnull(obj[k + 1])
      else
        return nil
      end
    elseif is_dict(obj) then
      obj = nonnull(obj[k])
    else
      return nil
    end
    if obj == nil then return nil end
  end
  return obj
end

return {
  name = "ThreeSpeak",
  hosts = { "3speak.tv", "www.3speak.tv" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    mmrl.report(video_id .. ": Downloading webpage")
    local webpage = mmrl.fetch(url, { require_ok = true, note = "Unable to download webpage", video_id = video_id }).body
    local json_str = mmrl.html_search_regex([[JSON\.parse\('([^']+)'\)]], webpage, "json", { video_id = video_id })
    -- The JSON text is itself escaped as a string, so it is read twice.
    local data_json = mmrl.parse_json(mmrl.parse_json('"' .. json_str .. '"', video_id), video_id)
    local video_json = mmrl.parse_json(key(data_json, "json_metadata", video_id), video_id)

    local media, subtitles = {}, {}
    local og_m3u8 = mmrl.html_search_regex([[<meta\s?property=\"ogvideo\"\s?content=\"([^\"]+)\">]], webpage, "og m3u8",
      { fatal = false })
    if truthy(og_m3u8) then
      local fmts, subs = m3u8(og_m3u8, video_id, { fatal = false, id = "https", no_ext = true })
      for _, f in ipairs(fmts) do media[#media + 1] = f end
      merge_subs(subtitles, subs)
    end
    local ipfs = path(video_json, "video", "info", "ipfs")
    if truthy(ipfs) then
      local fmts, subs = m3u8("https://ipfs.3speak.tv/ipfs/" .. py_str(ipfs), video_id, { fatal = false, id = "ipfs", no_ext = true })
      for _, f in ipairs(fmts) do media[#media + 1] = f end
      merge_subs(subtitles, subs)
    end
    local mp4_file = path(video_json, "video", "info", "file")
    if truthy(mp4_file) then
      local duration = path(video_json, "video", "info", "duration")
      local filesize = path(video_json, "video", "info", "filesize")
      media[#media + 1] = {
        kind = "video",
        url = "https://threespeakvideo.b-cdn.net/" .. video_id .. "/" .. py_str(mp4_file),
        ext = "mp4",
        format_id = "https-mp4",
        duration = type(duration) == "number" and duration or nil,
        filesize = math.type(filesize) == "integer" and filesize or nil,
        quality = 11,
        format_note = "Original file",
      }
    end

    local title = get(data_json, "title")
    if not truthy(title) then title = get(data_json, "root_title") end
    local created = get(data_json, "created")
    local tags = path(video_json, "video", "content", "tags")
    return {
      id = video_id,
      title = str(title),
      uploader = str(get(data_json, "author")),
      description = str(path(video_json, "video", "content", "description")),
      tags = is_list(tags) and tags or nil,
      thumbnail = str(path(video_json, "image", 0)),
      upload_date = type(created) == "string" and nonnull(mmrl.unified_strdate(created)) or nil,
      media = media,
      subtitles = subtitles,
    }
  end,
}
