-- HitRecord records (hitrecord.org/records/<id>): the video and its details from HitRecord's API, as yt-dlp's
-- HitRecordIE reads them.

local VALID = { [[https?://(?:www\.)?hitrecord\.org/records/(?P<id>\d+)]] }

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

return {
  name = "HitRecord",
  hosts = { "hitrecord.org", "www.hitrecord.org" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    local video = download_json("https://hitrecord.org/api/web/records/" .. video_id, video_id)
    local title = key(video, "title", video_id)
    local video_url = key(key(video, "source_url", video_id), "mp4_url", video_id)

    local tags
    local list = get(video, "tags")
    if is_list(list) and next(list) ~= nil then
      tags = {}
      for _, t in ipairs(list) do
        if is_dict(t) and type(t.text) == "string" and t.text ~= "" then tags[#tags + 1] = t.text end
      end
    end

    local body = get(video, "body")
    local user = get(video, "user")
    local username = get(user, "username")
    local uid = get(user, "id")
    if is_dict(user) and user.id == mmrl.null then uid = mmrl.null end
    return {
      id = video_id,
      title = title,
      description = type(body) == "string" and nonnull(mmrl.clean_html(body)) or nil,
      duration = nonnull(mmrl.float_or_none(get(video, "duration"), 1000)),
      timestamp = nonnull(mmrl.int_or_none(get(video, "created_at_i"))),
      uploader = type(username) == "string" and username or nil,
      uploader_id = uid ~= nil and py_str(uid) or nil,
      view_count = nonnull(mmrl.int_or_none(get(video, "total_views_count"))),
      like_count = nonnull(mmrl.int_or_none(get(video, "hearts_count"))),
      comment_count = nonnull(mmrl.int_or_none(get(video, "comments_count"))),
      tags = tags,
      single_format = true,
      media = { { url = video_url, kind = "video" } },
    }
  end,
}
