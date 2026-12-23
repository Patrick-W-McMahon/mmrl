-- Rinse FM shows (rinse.fm/shows/<slug>): the show's episodes with an audio file, from Rinse FM's API, as yt-dlp's
-- RinseFMArtistPlaylistIE lists them.

local VALID = { [[https?://(?:www\.)?rinse\.fm/shows/(?P<id>[^/?#]+)]] }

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


local AUDIO = {}
for _, e in ipairs({ "aac", "ape", "asf", "f4a", "f4b", "m4b", "m4r", "oga", "ogx", "spx", "vorbis", "wma", "weba", "aiff",
  "alac", "flac", "m4a", "mka", "mp3", "ogg", "opus", "wav" }) do AUDIO[e] = true end

-- RinseFMBaseIE._parse_entry: an episode as a video of RinseFM's own.
local function parse_entry(entry)
  local thumb
  local images = get(entry, "featuredImage")
  if is_list(images) and is_dict(images[1]) then
    local name = str(get(images[1], "filename"))
    if name ~= nil then thumb = (name ~= "" and ("https://rinse.imgix.net/media/" .. name) or name) end
  end
  local slug = str(get(entry, "slug"))
  local url = nonnull(mmrl.url_or_none(get(entry, "fileUrl")))
  local ts = get(entry, "episodeDate")
  return {
    id = str(get(entry, "id")),
    title = str(get(entry, "title")),
    release_timestamp = type(ts) == "string" and nonnull(mmrl.parse_iso8601(ts)) or nil,
    thumbnail = thumb,
    webpage_url = slug ~= nil and (slug ~= "" and ("https://rinse.fm/episodes/" .. slug) or slug) or nil,
    single_format = url ~= nil or nil,
    media = url ~= nil and { { kind = "audio", url = url, vcodec = "none" } } or {},
    ie = "RinseFM",
  }
end

return {
  name = "RinseFMArtistPlaylist",
  hosts = { "rinse.fm", "www.rinse.fm" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local playlist_id = m.id
    mmrl.report(playlist_id .. ": Downloading show data from API")
    local body = mmrl.fetch("https://rinse.fm/api/query/v1/shows/" .. playlist_id,
      { require_ok = true, note = "Unable to download JSON metadata", video_id = playlist_id }).body
    local data = mmrl.parse_json(body, playlist_id)
    local entries = {}
    local episodes = get(data, "episodes")
    local list = {}
    if is_list(episodes) then list = episodes
    elseif is_dict(episodes) then for _, k in ipairs(mmrl.keys(episodes)) do list[#list + 1] = episodes[k] end end
    for _, v in ipairs(list) do
      local f = is_dict(v) and v.fileUrl or nil
      if (f == mmrl.null or type(f) == "string") and AUDIO[mmrl.determine_ext(nonnull(f))] then
        entries[#entries + 1] = parse_entry(v)
      end
    end
    local info = get(data, "entry")
    return {
      type = "playlist",
      id = playlist_id,
      title = str(get(info, "title")),
      description = str(get(info, "description")),
      entries = entries,
    }
  end,
}
