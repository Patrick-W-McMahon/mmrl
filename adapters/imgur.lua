-- Imgur videos and animated images (imgur.com/<id>, i.imgur.com/<id>.gifv), as yt-dlp's
-- ImgurIE reads them: the media API for the file and the post's details, then the
-- .gifv page for its <source> formats, the original GIF and the Twitter card stream.

local VALID = [[https?://(?:i\.)?imgur\.com/(?!(?:a|gallery|t|topic|r)/)(?:[^/?#]+-)?(?P<id>[a-zA-Z0-9]+)]]
local CLIENT_ID = "546c25a59c58ad7"

local function tbl(v)
  if type(v) == "table" and v ~= mmrl.null then return v end
  return nil
end

local function str(v)
  if type(v) == "string" then return v end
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

local function stripped(v)
  local s = mmrl.strip_or_none(v)
  if s == "" then return nil end
  return s
end

-- The first of the fields that reads as an ISO 8601 time.
local function first_time(t, ...)
  for _, key in ipairs({ ... }) do
    local ts = t[key] ~= nil and mmrl.parse_iso8601(t[key]) or nil
    if ts ~= nil then return ts end
  end
  return nil
end

local function call_api(endpoint, video_id)
  mmrl.report(video_id .. ": Downloading JSON metadata")
  local r = mmrl.fetch("https://api.imgur.com/post/v1/" .. endpoint .. "/" .. video_id .. "?client_id=" .. CLIENT_ID ..
    "&include=media,account", { require_ok = true, note = "Unable to download JSON metadata", video_id = video_id })
  return mmrl.json_decode(r.body)
end

return {
  name = "Imgur",
  hosts = { "imgur.com", "i.imgur.com" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local video_id = m.id

    local data = call_api("media", video_id)
    local media0 = tbl(tbl(data) and tbl(data.media) and data.media[1])
    local metadata = media0 and tbl(media0.metadata)
    if not (media0 and (media0.type == "video" or (metadata and truthy(metadata.is_animated)))) then
      mmrl.fail(video_id .. " is not a video or animated image", video_id)
    end

    mmrl.report(video_id .. ": Downloading webpage")
    local page = mmrl.fetch("https://i.imgur.com/" .. video_id .. ".gifv", {
      fatal = false, note = "Unable to download webpage", video_id = video_id,
    })
    local webpage = page and page.body or ""
    local formats = {}

    local media_url = mmrl.url_or_none(media0.url)
    if media_url then
      local fmt = {
        kind = "video",
        url = media_url,
        ext = str(media0.ext),
        width = mmrl.int_or_none(media0.width),
        height = mmrl.int_or_none(media0.height),
        filesize = mmrl.int_or_none(media0.size),
      }
      if metadata and metadata.has_sound ~= nil and metadata.has_sound ~= mmrl.null and not truthy(metadata.has_sound) then
        fmt.acodec = "none"
      end
      if not fmt.ext or fmt.ext == "" then
        local ext = mmrl.mimetype2ext(media0.mime_type)
        fmt.ext = (ext and ext ~= "") and ext or mmrl.determine_ext(media_url)
      end
      if media0.type == "image" then
        fmt.acodec = "none"
        fmt.preference = -10
      end
      formats[#formats + 1] = fmt
    end

    local video_elements = mmrl.search_regex([[(?s)<div class="video-elements">(.*?)</div>]], webpage,
      "video elements", { default = mmrl.null })
    if video_elements then
      local function og_size(media_type)
        local size = {}
        for _, p in ipairs({ "width", "height" }) do
          size[p] = mmrl.int_or_none(mmrl.og_search_property(media_type .. ":" .. p, webpage, nil, { default = mmrl.null }))
        end
        return size
      end
      local size = og_size("video")
      if not size.width and not size.height then size = og_size("image") end

      formats = {}
      for source in mmrl.re_gmatch([[<source\s+src="(?P<src>[^"]+)"\s+type="(?P<type>[^"]+)"]], video_elements) do
        local slash = source.type:find("/", 1, true)
        formats[#formats + 1] = {
          kind = "video",
          format_id = slash and source.type:sub(slash + 1) ~= "" and source.type:sub(slash + 1) or nil,
          url = mmrl.proto_relative_url(source.src),
          ext = mmrl.mimetype2ext(source.type),
          width = size.width,
          height = size.height,
        }
      end

      -- The original GIF is in the page too.
      local gif = tbl(mmrl.search_json([[var\s+videoItem\s*=]], webpage, "GIF info", {
        video_id = video_id, transform_source = mmrl.js_to_json, fatal = false,
      }))
      local gif_url = gif and str(gif.gifUrl) and mmrl.proto_relative_url(gif.gifUrl) or nil
      local gif_size = gif and mmrl.int_or_none(gif.size) or nil
      if gif_url then
        formats[#formats + 1] = {
          kind = "video",
          url = gif_url,
          filesize = gif_size,
          width = size.width,
          height = size.height,
          format_id = "gif",
          preference = -10,
          ext = "gif",
          acodec = "none",
          vcodec = "gif",
          container = "gif",
        }
      end
    end

    local function search(name)
      return mmrl.html_search_meta(name, webpage, nil, { default = mmrl.null })
    end

    local twitter_url = mmrl.url_or_none(search("twitter:player:stream"))
    if twitter_url then
      formats[#formats + 1] = {
        kind = "video",
        format_id = "twitter",
        url = twitter_url,
        ext = mmrl.mimetype2ext(search("twitter:player:stream:content_type")),
        width = mmrl.int_or_none(search("twitter:width")),
        height = mmrl.int_or_none(search("twitter:height")),
      }
    end

    if #formats == 0 then
      mmrl.raise_no_formats("No sources found for video " .. video_id .. ". Maybe a plain image?", nil,
        { temp_id = video_id })
    end
    -- yt-dlp's _remove_duplicate_formats: the first format with each URL.
    local unique, seen = {}, {}
    for _, f in ipairs(formats) do
      if f.url == nil or not seen[f.url] then
        if f.url ~= nil then seen[f.url] = true end
        unique[#unique + 1] = f
      end
    end
    formats = unique

    local info = {
      id = video_id,
      title = mmrl.og_search_title(webpage, { default = mmrl.null }),
      description = get_description(mmrl.og_search_description(webpage, { default = "" })),
      media = formats,
      http_headers = { Accept = "*/*" },
    }
    local account = tbl(data.account)
    local account_id = data.account_id
    if account_id ~= nil and truthy(mmrl.int_or_none(account_id)) then info.uploader_id = mmrl.str_or_none(account_id) end
    info.uploader = account and stripped(account.username) or nil
    info.uploader_url = account and mmrl.url_or_none(account.avatar_url) or nil
    info.like_count = mmrl.int_or_none(data.upvote_count)
    info.dislike_count = mmrl.int_or_none(data.downvote_count)
    info.comment_count = mmrl.int_or_none(data.comment_count)
    if truthy(data.is_mature) then info.age_limit = 18 end
    info.timestamp = first_time(data, "updated_at", "created_at")
    info.release_timestamp = first_time(data, "created_at")

    if metadata then
      info.title = stripped(metadata.title) or info.title
      info.description = get_description(metadata.description) or info.description
      info.duration = mmrl.float_or_none(metadata.duration) or info.duration
      info.timestamp = first_time(metadata, "updated_at", "created_at") or info.timestamp
      info.release_timestamp = first_time(metadata, "created_at") or info.release_timestamp
    end

    local thumbnail = search({ "thumbnailUrl", "twitter:image", "og:image" })
    if thumbnail then
      info.thumbnails = { { url = thumbnail, http_headers = { Accept = "*/*" } } }
    end
    return info
  end,
}
