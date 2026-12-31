-- Truth Social posts (truthsocial.com/@<user>/<id>): the post's first attachment from Truth Social's status API, as
-- yt-dlp's TruthIE reads it. yt-dlp asks to impersonate a browser here; mmrl warns and sends the request as usual.

local VALID = { [[https?://truthsocial\.com/@[^/?#]+(?:/posts)?/(?P<id>\d+)]] }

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
-- Python's `a or b` on JSON values.
local function truthy(v)
  if v == nil or v == mmrl.null or v == false or v == 0 or v == "" then return false end
  if type(v) == "table" and next(v) == nil then return false end
  return true
end

local function is_list(x) return type(x) == "table" and x ~= mmrl.null and (next(x) == nil or #x > 0) end

return {
  name = "Truth",
  hosts = { "truthsocial.com" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    mmrl.report(video_id .. ": Downloading JSON metadata")
    local status = mmrl.parse_json(mmrl.fetch("https://truthsocial.com/api/v1/statuses/" .. video_id,
      { impersonate = true, require_ok = true, note = "Unable to download JSON metadata", video_id = video_id }).body, video_id)
    local account = get(status, "account")
    local uploader_id = nonnull(mmrl.strip_or_none(get(account, "username")))
    local attachments = key(status, "media_attachments", video_id)
    if not is_list(attachments) or attachments[1] == nil then mmrl.fail("list index out of range", nil, { bare = true }) end
    local media_url = key(attachments[1], "url", video_id)
    local description = nonnull(mmrl.strip_or_none(nonnull(mmrl.clean_html(get(status, "content")))))
    if description == "" then description = nil end
    return {
      id = video_id,
      title = "",
      single_format = true,
      media = { { kind = "video", url = media_url } },
      description = description,
      timestamp = nonnull(mmrl.unified_timestamp(get(status, "created_at"))),
      uploader = nonnull(mmrl.strip_or_none(get(account, "display_name"))),
      uploader_id = uploader_id,
      uploader_url = (uploader_id ~= nil and uploader_id ~= "") and ("https://truthsocial.com/@" .. uploader_id) or "",
      repost_count = nonnull(mmrl.int_or_none(get(status, "reblogs_count"))),
      like_count = nonnull(mmrl.int_or_none(get(status, "favourites_count"))),
      comment_count = nonnull(mmrl.int_or_none(get(status, "replies_count"))),
    }
  end,
}
