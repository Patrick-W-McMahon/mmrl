-- StreetVoice songs (streetvoice.com/<user>/songs/<id>): the song's details and its HLS, MP3 and original files from
-- StreetVoice's API, as yt-dlp's StreetVoiceIE reads them.

local VALID = { [[https?://(?:.+?\.)?streetvoice\.com/[^/]+/songs/(?P<id>[0-9]+)]] }

local function is_dict(x) return type(x) == "table" and x ~= mmrl.null and (next(x) == nil or #x == 0) end

local function nonnull(v) if v == mmrl.null then return nil end return v end

-- Python's obj[k] on JSON: a KeyError becomes yt-dlp's extractor error for `id`, or with no id the bare KeyError.
local function key(obj, k, id)
  if not is_dict(obj) or obj[k] == nil then
    if id == nil then mmrl.fail("'" .. k .. "'", nil, { bare = true }) end
    mmrl.fail(id .. ": An extractor error has occurred. (caused by KeyError('" .. k .. "'))", nil,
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


-- Python's `a or b` on JSON values.
local function truthy(v)
  if v == nil or v == mmrl.null or v == false or v == 0 or v == "" then return false end
  if type(v) == "table" and next(v) == nil then return false end
  return true
end


local FIELDS = "album,comments_count,created_at,id,image,length,likes_count,name,nickname,plays_count,profile,share_count,synopsis,user,username"

return {
  name = "StreetVoice",
  hosts = { "streetvoice.com", "*.streetvoice.com" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local song_id = m.id
    local base_url = "https://streetvoice.com/api/v4/song/" .. song_id .. "/"
    local song = download_json(base_url .. "?" .. mmrl.urllib.urlencode({ { "fields", FIELDS } }), song_id)
    local title = key(song, "name", song_id)

    local media = {}
    for _, pair in ipairs({ { "hls/file", "hls" }, { "file", "http" }, { "file/original", "original" } }) do
      local suffix, format_id = pair[1], pair[2]
      mmrl.report(song_id .. ": Downloading " .. format_id .. " format URL")
      local r = mmrl.fetch(base_url .. suffix .. "/", { method = "POST", body = "", require_ok = true, fatal = false,
        note = "Unable to download JSON metadata", video_id = song_id })
      local data = r and mmrl.parse_json(r.body, song_id, { fatal = false }) or nil
      if not truthy(data) then data = {} end
      local f_url = get(data, "file")
      if truthy(f_url) then
        local f = { kind = "audio", ext = "mp3", format_id = format_id, url = f_url, vcodec = "none" }
        if format_id == "hls" then f.protocol = "hls" end
        local abr = mmrl.search_regex([[\.mp3\.(\d+)k]], f_url, "bitrate", { default = mmrl.null })
        if abr ~= mmrl.null and abr ~= nil then
          abr = math.tointeger(tonumber(abr))
          f.abr_kbps = abr
          f.bitrate_kbps = abr
        end
        media[#media + 1] = f
      end
    end

    local user = get(song, "user")
    if not truthy(user) then user = {} end
    local username = get(user, "username")
    local function count(x) return nonnull(mmrl.int_or_none(get(song, x .. "_count"))) end
    local profile = get(user, "profile")
    local album = get(song, "album")
    local uploader_id = get(user, "id")
    return {
      id = song_id,
      title = title,
      media = media,
      description = nonnull(mmrl.strip_or_none(get(song, "synopsis"))),
      thumbnail = get(song, "image"),
      duration = nonnull(mmrl.int_or_none(get(song, "length"))),
      timestamp = nonnull(mmrl.parse_iso8601(get(song, "created_at"))),
      uploader = get(profile, "nickname"),
      uploader_id = uploader_id ~= nil and nonnull(mmrl.str_or_none(uploader_id)) or nil,
      uploader_url = truthy(username) and mmrl.resolve_url(url, "/" .. py_str(username) .. "/") or nil,
      view_count = count("plays"),
      like_count = count("likes"),
      comment_count = count("comments"),
      repost_count = count("share"),
      track = title,
      track_id = song_id,
      album = get(album, "name"),
    }
  end,
}
