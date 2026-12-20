-- Imgur galleries (imgur.com/gallery/<id>, imgur.com/t/<topic>/<id>, imgur.com/r/<sub>/<id>), as yt-dlp's
-- ImgurGalleryIE reads them: an album's videos and animated images as a playlist, a gallery
-- of one video as that video with the gallery's title, and anything else as an Imgur post.

local VALID = [[https?://(?:i\.)?imgur\.com/(?:gallery|(?:t(?:opic)?|r)/[^/?#]+)/(?:[^/?#]+-)?(?P<id>[a-zA-Z0-9]+)]]
local CLIENT_ID = "546c25a59c58ad7"
-- A gallery of exactly one video is that video; an album of one is still a playlist.
local GALLERY = true

local function tbl(v)
  if type(v) == "table" and v ~= mmrl.null then return v end
  return nil
end

local function truthy(v)
  return v ~= nil and v ~= mmrl.null and v ~= false and v ~= "" and v ~= 0
end

-- yt-dlp's ImgurBaseIE.get_description: Imgur's own boilerplate is no description.
local function get_description(s)
  if type(s) ~= "string" then return nil end
  if s:find("Discover the magic of the internet at Imgur", 1, true) then return nil end
  if s == "" then return nil end
  return s
end

local function imgur_result(item_id, info)
  local result = { type = "url", url = "https://imgur.com/" .. item_id, ie = "Imgur", id = item_id }
  for k, v in pairs(info or {}) do result[k] = v end
  return result
end

return {
  name = "imgur:gallery",
  key = "ImgurGallery",
  hosts = { "imgur.com", "i.imgur.com" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local gallery_id = m.id

    mmrl.report(gallery_id .. ": Downloading JSON metadata")
    local r = mmrl.fetch("https://api.imgur.com/post/v1/albums/" .. gallery_id .. "?client_id=" .. CLIENT_ID ..
      "&include=media,account", {
      fatal = false, expected_status = 404, note = "Unable to download JSON metadata", video_id = gallery_id,
    })
    local data
    if r then
      local ok, decoded = pcall(mmrl.json_decode, r.body)
      if ok then
        data = tbl(decoded)
      else
        mmrl.warn("Failed to parse JSON", gallery_id)
      end
    end

    local info = {}
    if data then
      local title = mmrl.strip_or_none(data.title)
      if title ~= "" then info.title = title end
      info.description = get_description(data.description)
    end

    if data and truthy(data.is_album) then
      local items = {}
      for _, media in ipairs(tbl(data.media) or {}) do
        media = tbl(media)
        local metadata = media and tbl(media.metadata)
        if media and (media.type == "video" or (metadata and truthy(metadata.is_animated))) then
          local id = mmrl.str_or_none(media.id)
          if id and id ~= "" then items[#items + 1] = id end
        end
      end

      if not (GALLERY and #items == 1) then
        local entries = {}
        for i, id in ipairs(items) do entries[i] = imgur_result(id) end
        local result = { type = "playlist", id = gallery_id, entries = entries }
        for k, v in pairs(info) do result[k] = v end
        return result
      end
      gallery_id = items[1]
    end

    info.transparent = true
    return imgur_result(gallery_id, info)
  end,
}
