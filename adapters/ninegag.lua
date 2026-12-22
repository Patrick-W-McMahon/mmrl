-- 9GAG (9gag.com): animated posts from 9GAG's post API, as yt-dlp's NineGagIE reads them.

local VALID = [[https?://(?:www\.)?9gag\.com/gag/(?P<id>[^/?&#]+)]]

-- JSON null comes back as mmrl.null; treat it as missing.
local function v(x)
  if x == mmrl.null then return nil end
  return x
end

local function is_table(x) return type(x) == "table" and x ~= mmrl.null end

-- Python's truthiness, for values read from JSON.
local function truthy(x)
  x = v(x)
  if x == nil or x == false or x == "" or x == 0 then return false end
  if type(x) == "table" then return next(x) ~= nil end
  return true
end

-- Python's str.strip("image"): every one of those letters goes from both ends.
local function strip_image(s)
  return (s:gsub("^[image]+", ""):gsub("[image]+$", ""))
end

local function key_error(key, video_id)
  mmrl.fail(video_id .. ": An extractor error has occurred. (caused by KeyError('" .. key .. "'))",
    nil, { expected = false, bare = true })
end

local function copy(t)
  local c = {}
  for k, x in pairs(t) do c[k] = x end
  return c
end

return {
  name = "9gag",
  key = "NineGag",
  hosts = { "9gag.com", "www.9gag.com" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local post_id = m.id

    mmrl.report(post_id .. ": Downloading JSON metadata")
    local r = mmrl.fetch(mmrl.update_url_query("https://9gag.com/v1/post", { { "id", post_id } }), {
      require_ok = true, note = "Unable to download JSON metadata", video_id = post_id, impersonate = true,
    })
    local data = mmrl.parse_json(r.body, post_id)
    if not is_table(data) or data.data == nil then key_error("data", post_id) end
    if not is_table(data.data) or data.data.post == nil then key_error("post", post_id) end
    local post = data.data.post
    if not is_table(post) then post = {} end

    if v(post.type) ~= "Animated" then
      mmrl.raise_no_formats("The given url does not contain a video", nil, { temp_id = post_id })
    end

    local duration
    local formats, thumbnails = {}, {}
    local images = is_table(post.images) and post.images or {}
    for _, key in ipairs(mmrl.keys(images)) do
      local image = images[key]
      local image_url = is_table(image) and mmrl.url_or_none(image.url) or nil
      if image_url then
        local ext = mmrl.determine_ext(image_url)
        local image_id = strip_image(key)
        local common = {
          url = image_url,
          width = mmrl.int_or_none(v(image.width)),
          height = mmrl.int_or_none(v(image.height)),
        }
        if ext == "jpg" or ext == "png" then
          local webp_url = v(image.webpUrl)
          if truthy(webp_url) then
            local t = copy(common)
            t.id = image_id .. "-webp"
            t.url = webp_url
            thumbnails[#thumbnails + 1] = t
          end
          common.id = image_id
          common.ext = ext
          thumbnails[#thumbnails + 1] = common
        elseif ext == "webm" or ext == "mp4" then
          if not truthy(duration) then duration = mmrl.int_or_none(v(image.duration)) end
          common.kind = "video"
          common.acodec = image.hasAudio == 0 and "none" or nil
          for _, vcodec in ipairs({ "vp8", "vp9", "h265" }) do
            local c_url = v(image[vcodec .. "Url"])
            if truthy(c_url) then
              local c_f = copy(common)
              c_f.format_id = image_id .. "-" .. vcodec
              c_f.url = c_url
              c_f.vcodec = vcodec
              formats[#formats + 1] = c_f
            end
          end
          common.ext = ext
          common.format_id = image_id
          formats[#formats + 1] = common
        end
      end
    end

    local section = is_table(post.postSection) and v(post.postSection.name) or nil

    local tags
    local post_tags = v(post.tags)
    if truthy(post_tags) then
      tags = {}
      for _, tag in ipairs(post_tags) do
        local tag_key = is_table(tag) and v(tag.key) or nil
        if truthy(tag_key) then tags[#tags + 1] = tag_key end
      end
    end

    local creator = is_table(post.creator) and post.creator or {}
    local title = v(post.title)
    if title ~= nil then title = mmrl.html_unescape(title) end

    return {
      id = post_id,
      title = title,
      timestamp = mmrl.int_or_none(v(post.creationTs)),
      duration = duration,
      uploader = v(creator.fullName),
      uploader_id = v(creator.username),
      uploader_url = mmrl.url_or_none(v(creator.profileUrl)),
      media = formats,
      thumbnails = thumbnails,
      like_count = mmrl.int_or_none(v(post.upVoteCount)),
      dislike_count = mmrl.int_or_none(v(post.downVoteCount)),
      comment_count = mmrl.int_or_none(v(post.commentsCount)),
      age_limit = post.nsfw == 1 and 18 or nil,
      categories = truthy(section) and { section } or nil,
      tags = tags,
    }
  end,
}
