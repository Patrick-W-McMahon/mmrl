-- Audiodraft contest entries (<contest>.audiodraft.com/entry/<id>): the entry the page's player plays, as yt-dlp's
-- AudiodraftCustomIE reads it.

local VALID = { [[https?://(?:[-\w]+)\.audiodraft\.com/entry/(?P<id>\d+)]] }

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

local function py_str(v)
  if math.type(v) == "integer" then return tostring(v) end
  if type(v) == "number" then return mmrl.str_or_none(v) end
  return tostring(v)
end

-- _audiodraft_extract_from_id: the entry Audiodraft's player gives for a player entry id.
local function extract_from_id(player_entry_id, video_id)
  mmrl.report(player_entry_id .. ": Downloading JSON metadata")
  local body = mmrl.fetch("https://www.audiodraft.com/scripts/general/player/getPlayerInfoNew.php", {
    method = "POST", body = "id=" .. player_entry_id,
    headers = { ["Content-type"] = "application/x-www-form-urlencoded; charset=UTF-8", ["X-Requested-With"] = "XMLHttpRequest" },
    require_ok = true, note = "Unable to download JSON metadata", video_id = player_entry_id }).body
  local data = mmrl.parse_json(body, player_entry_id)
  -- A missing field names the id from the link, as yt-dlp's error does.
  local id = py_str(key(data, "entry_id", video_id))
  local title = get(data, "entry_title")
  local path = key(data, "path", video_id)
  return {
    id = id,
    title = title,
    uploader = get(data, "designer_name"),
    uploader_id = get(data, "designer_id"),
    webpage_url = get(data, "entry_url") or mmrl.null,
    like_count = nonnull(mmrl.int_or_none(get(data, "entry_likes"))),
    average_rating = nonnull(mmrl.int_or_none(get(data, "entry_rating"))),
    single_format = true,
    media = { { url = path, kind = "audio", vcodec = "none", ext = "mp3" } },
  }
end

return {
  name = "Audiodraft:custom",
  key = "AudiodraftCustom",
  hosts = { "*.audiodraft.com" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    mmrl.report(video_id .. ": Downloading webpage")
    local page = mmrl.fetch(url, { require_ok = true, note = "Unable to download webpage", video_id = video_id }).body
    -- yt-dlp passes the id as the name here, so "play entry id" is the default when the page has no player.
    local player_entry_id = mmrl.search_regex([[playAudio\('(player_entry_\d+)'\);]], page, video_id,
      { default = "play entry id" })
    return extract_from_id(player_entry_id, video_id)
  end,
}
