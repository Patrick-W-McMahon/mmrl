-- CrowdBunker channels (crowdbunker.com/@<name>): the channel's posts, page by page, from the divulg.org API as a
-- playlist of CrowdBunker videos, as yt-dlp's CrowdBunkerChannelIE reads them.

local VALID = { [[https?://(?:www\.)?crowdbunker\.com/@(?P<id>[^/?#$&]+)]] }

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

-- One page of the channel's posts: yt-dlp reads them from a generator, so the first page is read only once the
-- playlist is announced, and a failed page ends the list.
local function list_page(playlist_id, page, last)
  local q = truthy(last) and ("?" .. mmrl.urllib.urlencode({ { "after", last } })) or ""
  mmrl.report(playlist_id .. ": Downloading Page " .. page)
  local body = mmrl.fetch("https://api.divulg.org/organization/" .. playlist_id .. "/posts" .. q,
    { require_ok = true, note = "Unable to download JSON metadata", video_id = playlist_id,
      headers = { accept = "application/json, text/plain, */*" } }).body
  local channel_json = mmrl.parse_json(body, playlist_id)
  local entries = {}
  local items = get(channel_json, "items")
  for _, item in ipairs(is_list(items) and items or {}) do
    local v_id = get(item, "uid")
    if truthy(v_id) then
      local vid = py_str(v_id)
      entries[#entries + 1] = { type = "url", url = "https://crowdbunker.com/v/" .. vid, ie = "CrowdBunker", id = vid }
    end
  end
  local result = { type = "playlist", entries = entries }
  local next_last = get(channel_json, "last")
  if truthy(next_last) then result.next_page = mmrl.json_encode({ playlist_id, page + 1, py_str(next_last) }) end
  return result
end

return {
  name = "CrowdBunkerChannel",
  hosts = { "crowdbunker.com", "www.crowdbunker.com" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    return { type = "playlist", id = m.id, next_page = mmrl.json_encode({ m.id, 0, mmrl.null }) }
  end,

  page = function(token)
    local t = mmrl.json_decode(token)
    return list_page(t[1], t[2], nonnull(t[3]))
  end,
}
