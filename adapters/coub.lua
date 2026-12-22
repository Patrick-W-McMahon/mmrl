-- Coub (coub.com): coubs from Coub's v2 API, as yt-dlp's CoubIE reads them.

local VALID = [[(?:coub:|https?://(?:coub\.com/(?:view|embed|coubs)/|c-cdn\.coub\.com/fb-player\.swf\?.*\bcoub(?:ID|id)=))(?P<id>[\da-z]+)]]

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

-- dict.get(key, {}): a missing key gives an empty table; a value that is there is kept.
local function get_table(t, key)
  if not is_table(t) then return {} end
  local x = t[key]
  if x == nil then return {} end
  return x
end

local QUALITY = mmrl.qualities({ "low", "med", "high", "higher" })
local SOURCE = mmrl.qualities({ "mobile", "iphone", "html5" })

return {
  name = "Coub",
  hosts = { "coub.com", "c-cdn.coub.com" },
  schemes = { "coub" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local video_id = m.id

    mmrl.report(video_id .. ": Downloading JSON metadata")
    local r = mmrl.fetch("http://coub.com/api/v2/coubs/" .. video_id .. ".json", {
      require_ok = true, note = "Unable to download JSON metadata", video_id = video_id,
    })
    local coub = mmrl.parse_json(r.body, video_id)

    if truthy(coub.error) then
      mmrl.fail("Coub said: " .. mmrl.str_or_none(coub.error), video_id)
    end

    local file_versions = coub.file_versions or {}
    local formats = {}

    local html5 = get_table(file_versions, "html5")
    for _, kind in ipairs(is_table(html5) and mmrl.keys(html5) or {}) do
      local items = html5[kind]
      if (kind == "video" or kind == "audio") and is_table(items) and #items == 0 then
        for _, quality in ipairs(mmrl.keys(items)) do
          local item = items[quality]
          if is_table(item) and #item == 0 and truthy(item.url) then
            formats[#formats + 1] = {
              kind = kind,
              url = item.url,
              format_id = "html5-" .. kind .. "-" .. tostring(quality),
              filesize = mmrl.int_or_none(v(item.size)),
              vcodec = kind == "audio" and "none" or nil,
              acodec = kind == "video" and "none" or nil,
              quality = QUALITY(quality),
              source_preference = SOURCE("html5"),
            }
          end
        end
      end
    end

    local iphone_url = v(get_table(file_versions, "iphone").url)
    if truthy(iphone_url) then
      formats[#formats + 1] = {
        kind = "video",
        url = iphone_url,
        format_id = "iphone",
        source_preference = SOURCE("iphone"),
      }
    end

    local mobile_url = v(get_table(file_versions, "mobile").audio_url)
    if truthy(mobile_url) then
      formats[#formats + 1] = {
        kind = "video",
        url = mobile_url,
        format_id = "mobile-audio",
        source_preference = SOURCE("mobile"),
      }
    end

    local channel = get_table(coub, "channel")
    if not is_table(channel) then channel = {} end
    local published = v(coub.published_at)
    if not truthy(published) then published = v(coub.created_at) end
    local views = v(coub.views_count)
    if not truthy(views) then views = v(coub.views_increase_count) end

    local age_restricted = v(coub.age_restricted)
    if coub.age_restricted == nil then age_restricted = v(coub.age_restricted_by_admin) end
    local age_limit
    if age_restricted ~= nil then
      age_limit = age_restricted == true and 18 or 0
    end

    return {
      id = video_id,
      title = coub.title,
      thumbnail = v(coub.picture),
      duration = mmrl.float_or_none(v(coub.duration)),
      timestamp = mmrl.parse_iso8601(published),
      uploader = v(channel.title),
      uploader_id = v(channel.permalink),
      view_count = mmrl.int_or_none(views),
      like_count = mmrl.int_or_none(v(coub.likes_count)),
      repost_count = mmrl.int_or_none(v(coub.recoubs_count)),
      age_limit = age_limit,
      media = formats,
    }
  end,
}
