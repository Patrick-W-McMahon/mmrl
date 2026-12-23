-- CloudyCDN and Backscreen embeds (embed.cloudycdn.services/<site>/media/<id>): the player's HLS sources and
-- details, posted for as the embed does, as yt-dlp's CloudyCDNIE reads them.

local VALID = { [[(?:https?:)?//embed\.(?P<domain>cloudycdn\.services|backscreen\.com)/(?P<site_id>[^/?#]+)/media/(?P<id>[\w-]+)]] }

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

-- _download_json: the API's JSON, fatal.
local function download_json(url, id, opts)
  mmrl.report(id .. ": Downloading JSON metadata")
  local o = { require_ok = true, note = "Unable to download JSON metadata", video_id = id }
  for k, v in pairs(opts or {}) do o[k] = v end
  local body = mmrl.fetch(url, o).body
  return mmrl.parse_json(body, id)
end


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

-- yt-dlp's parse_resolution.

-- _merge_subtitles: each language's tracks after the ones already there.
local function merge_subs(target, subs)
  for _, lang in ipairs(subs and mmrl.keys(subs) or {}) do
    local have = target[lang] or {}
    for _, t in ipairs(subs[lang]) do have[#have + 1] = t end
    target[lang] = have
  end
end

return {
  name = "CloudyCDN",
  hosts = { "embed.cloudycdn.services", "embed.backscreen.com" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local domain, site_id, video_id = m.domain, m.site_id, m.id
    local data = download_json("https://player." .. domain .. "/player/" .. site_id .. "/media/" .. video_id .. "/", video_id, {
      method = "POST",
      body = mmrl.urllib.urlencode({ { "version", "6.4.0" }, { "referer", url } }),
      headers = { ["Content-Type"] = "application/x-www-form-urlencoded" },
    })

    local media, subtitles = {}, mmrl.ordered()
    local source = get(data, "source")
    local sources = get(source, "sources")
    for _, s in ipairs(is_list(sources) and sources or {}) do
      local m3u8_url = mmrl.url_or_none(get(s, "src"))
      if m3u8_url then
        local fmts, subs = m3u8(m3u8_url, video_id, { fatal = false, no_ext = true })
        for _, f in ipairs(fmts) do
          -- Video-only renditions come without an audio codec to say so.
          if type(f.url) == "string" and mmrl.re_search([[chunklist_b\d+_vo_]], f.url) then f.acodec = "none" end
          media[#media + 1] = f
        end
        merge_subs(subtitles, subs)
      end
    end

    local name, upload = get(data, "name"), get(data, "upload_date")
    return {
      id = video_id,
      media = media,
      subtitles = subtitles,
      title = type(name) == "string" and name or nil,
      duration = nonnull(mmrl.int_or_none(get(data, "duration"))),
      timestamp = type(upload) == "string" and nonnull(mmrl.parse_iso8601(upload)) or nil,
      thumbnail = mmrl.url_or_none(get(source, "poster")),
    }
  end,
}
