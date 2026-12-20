-- The Internet Archive (archive.org/details/... and /embed/...), as yt-dlp's ArchiveOrgIE reads it:
-- the item's tracks from the embeddable player's playlist, then their files and the item's
-- details from the metadata API. One track is a video; several are a playlist.

local NAME = "archive.org"
local VALID = [[https?://(?:www\.)?archive\.org/(?:details|embed)/(?P<id>[^?#]+)(?:[?].*)?$]]

-- yt-dlp's KNOWN_EXTENSIONS: its video, audio and manifest extensions.
local KNOWN = {}
for _, e in ipairs({
  "3g2", "3gp", "f4v", "mk3d", "divx", "mpg", "ogv", "m4v", "wmv", "avi", "flv", "mkv", "mov", "mp4", "webm",
  "aac", "ape", "asf", "f4a", "f4b", "m4b", "m4r", "oga", "ogx", "spx", "vorbis", "wma", "weba",
  "aiff", "alac", "flac", "m4a", "mka", "mp3", "ogg", "opus", "wav",
  "f4f", "f4m", "m3u8", "smil", "mpd",
}) do KNOWN[e] = true end

local function is_table(v) return type(v) == "table" and v ~= mmrl.null end
local function str(v) if type(v) == "string" then return v end end

-- Python's truth: nil, false, "", 0 and empty tables are false.
local function truthy(v)
  if v == nil or v == false or v == mmrl.null or v == "" or v == 0 then return false end
  if type(v) == "table" then return next(v) ~= nil end
  return true
end

-- yt-dlp's ('description', ({str}, (..., all, {' '.join})), {clean_html}, filter, any): the text, or a
-- list of texts joined with spaces, without its HTML; nothing when that is empty.
local function description_of(v)
  if type(v) == "string" then
    local text = mmrl.clean_html(v)
    if text and text ~= "" then return text end
    return nil
  end
  if is_table(v) then
    local parts = {}
    for _, p in ipairs(v) do
      if type(p) == "string" then parts[#parts + 1] = p end
    end
    local text = mmrl.clean_html(table.concat(parts, " "))
    if text and text ~= "" then return text end
  end
  return nil
end

-- ('creator', (None, ...), {str}, filter, all, filter): the creator, or the creators listed, without
-- empty ones; nothing when none is left.
local function creators_of(v)
  local out = {}
  if type(v) == "string" then
    if v ~= "" then out[1] = v end
  elseif is_table(v) then
    for _, c in ipairs(v) do
      if type(c) == "string" and c ~= "" then out[#out + 1] = c end
    end
  end
  if #out > 0 then return out end
  return nil
end

-- yt-dlp's merge_dicts: the first dict's values win, except that text fills an empty text.
local function merge(...)
  local merged = {}
  for _, d in ipairs({ ... }) do
    for k, v in pairs(d) do
      if (v ~= nil and merged[k] == nil) or (type(v) == "string" and merged[k] == "") then merged[k] = v end
    end
  end
  return merged
end

local function first_of(t, keys, convert)
  for _, k in ipairs(keys) do
    local v = convert(t[k])
    if v ~= nil then return v end
  end
  return nil
end

return {
  name = NAME,
  key = "ArchiveOrg",
  hosts = { "archive.org", "www.archive.org" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    local video_id = mmrl.urllib.unquote_plus(m.id)
    local identifier, entry_id = video_id:match("^([^/]*)/(.*)$")
    if not identifier then identifier, entry_id = video_id, "" end

    -- The metadata API does not say which files are tracks, so the player's playlist does.
    mmrl.report(identifier .. ": Downloading webpage")
    local embed = mmrl.fetch("https://archive.org/embed/" .. identifier, {
      require_ok = true, note = "Unable to download webpage", video_id = identifier,
    })
    local _, element = mmrl.get_element_text_and_html_by_tag("play-av", embed.body)
    local playlist = mmrl.json_decode(mmrl.extract_attributes(element).playlist)

    local order, entries = {}, {}
    for _, p in ipairs(is_table(playlist) and playlist or {}) do
      if is_table(p) and type(p.orig) == "string" and (entry_id == "" or p.orig == entry_id) then
        if not entries[p.orig] then order[#order + 1] = p.orig end
        -- yt-dlp reads the player's caption tracks but files them under the track's label rather than
        -- under subtitles, so its subtitles stay empty; mmrl leaves the tracks out.
        entries[p.orig] = {
          media = {},
          thumbnails = {},
          artist = str(p.artist),
          track = str(p.title),
          subtitles = mmrl.ordered(),
        }
      end
    end

    mmrl.report(identifier .. ": Downloading JSON metadata")
    local r = mmrl.fetch("https://archive.org/metadata/" .. identifier, {
      require_ok = true, note = "Unable to download JSON metadata", video_id = identifier,
    })
    local metadata = mmrl.json_decode(r.body)
    local md = metadata.metadata
    identifier = md.identifier

    local info = {
      title = str(md.title),
      description = description_of(md.description),
      uploader = first_of(md, { "uploader", "adder" }, str),
      creators = creators_of(md.creator),
      license = mmrl.url_or_none(md.licenseurl),
      release_date = mmrl.unified_strdate(md.date),
      timestamp = first_of(md, { "publicdate", "addeddate" }, mmrl.unified_timestamp),
      location = str(md.venue),
      release_year = mmrl.int_or_none(md.year),
      id = identifier,
      webpage_url = "https://archive.org/details/" .. identifier,
    }

    -- Files on an account's own private list are left out, as yt-dlp leaves them out for a visitor who is
    -- not signed in.
    local signed_in = (mmrl.get_cookies("https://archive.org") or {})["logged-in-sig"] ~= nil

    for _, f in ipairs(is_table(metadata.files) and metadata.files or {}) do
      local entry
      if is_table(f) and type(f.name) == "string" and entries[f.name] then
        entries[f.name] = merge(entries[f.name], {
          id = identifier .. "/" .. f.name,
          title = first_of(f, { "title", "name" }, str),
          display_id = f.name,
          description = description_of(f.description),
          creators = creators_of(f.creator),
          duration = mmrl.parse_duration(f.length),
          track_number = mmrl.int_or_none(f.track),
          album = str(f.album),
          release_year = mmrl.int_or_none(f.year),
        })
        entry = entries[f.name]
      elseif is_table(f) and type(f.original) == "string" and entries[f.original] then
        entry = entries[f.original]
      end

      if entry then
        local download = "https://archive.org/download/" .. identifier .. "/"
        if f.format == "Thumbnail" then
          -- yt-dlp gives the thumbnail's width as its height too.
          local thumb = {
            url = download .. f.name,
            width = mmrl.int_or_none(f.width),
            height = mmrl.int_or_none(f.width),
            filesize = mmrl.int_or_none(f.size),
          }
          if #f.name <= 256 then thumb.id = f.name end
          entry.thumbnails[#entry.thumbnails + 1] = thumb
        end

        local extension = f.name:match("%.([^.]*)$")
        if extension and KNOWN[extension] and (not truthy(f.private) or signed_in) then
          entry.media[#entry.media + 1] = {
            kind = "video",
            url = download .. mmrl.urllib.quote(f.name),
            format = str(f.format),
            width = mmrl.int_or_none(f.width),
            height = mmrl.int_or_none(f.height),
            filesize = mmrl.int_or_none(f.size),
            protocol = "http",
            source_preference = f.source == "original" and 0 or -1,
            format_note = str(f.source),
          }
        end
      end
    end

    for _, name in ipairs(order) do entries[name]._format_sort_fields = { "source" } end

    if #order == 1 then
      -- One track: it is the video.
      local only = entries[order[1]]
      if entry_id ~= "" then info = merge(only, info) else info = merge(info, only) end
    else
      local list = {}
      for _, name in ipairs(order) do list[#list + 1] = entries[name] end
      info.type = "playlist"
      info.entries = list
    end

    if is_table(metadata.reviews) and #metadata.reviews > 0 then
      local comments = {}
      for _, review in ipairs(metadata.reviews) do
        if is_table(review) then
          -- In yt-dlp's order, which its JSON keeps.
          local c = mmrl.ordered()
          c.id = mmrl.str_or_none(review.review_id)
          c.author = str(review.reviewer)
          c.text = mmrl.join_nonempty({ review.reviewtitle, review.reviewbody }, { delim = "\n\n" })
          c.timestamp = mmrl.unified_timestamp(review.createdate)
          c.parent = "root"
          comments[#comments + 1] = c
        end
      end
      info.comments = comments
    end

    return info
  end,
}
