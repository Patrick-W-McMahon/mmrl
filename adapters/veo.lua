-- Veo matches (app.veo.co/matches/<id>): the match's video files from Veo's app API, as yt-dlp's VeoIE reads them. A
-- panoramic file is listed only once a request shows it is there.

local VALID = { [[https?://app\.veo\.co/matches/(?P<id>[0-9A-Za-z-_]+)]] }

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

-- _extract_m3u8_formats_and_subtitles: the HLS playlist's formats and subtitles. `fatal` false keeps going without them.
-- Python's `a or b` on JSON values.
local function truthy(v)
  if v == nil or v == mmrl.null or v == false or v == 0 or v == "" then return false end
  if type(v) == "table" and next(v) == nil then return false end
  return true
end

-- yt-dlp's parse_resolution.

return {
  name = "Veo",
  hosts = { "app.veo.co" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    local metadata = download_json("https://app.veo.co/api/app/matches/" .. video_id, video_id)
    mmrl.report(video_id .. ": Downloading video data")
    local video_data = mmrl.parse_json(mmrl.fetch("https://app.veo.co/api/app/matches/" .. video_id .. "/videos",
      { require_ok = true, note = "Unable to download JSON metadata", video_id = video_id }).body, video_id)

    local media = {}
    for _, fmt in ipairs(is_list(video_data) and video_data or {}) do
      local mimetype = nonnull(mmrl.str_or_none(get(fmt, "mime_type")))
      local format_url = nonnull(mmrl.url_or_none(get(fmt, "url")))
      if format_url ~= nil and mimetype ~= "video/mp2t" then
        local height = nonnull(mmrl.int_or_none(get(fmt, "height")))
        local render_type = nonnull(mmrl.str_or_none(get(fmt, "render_type")))
        local format_id = (truthy(render_type) and truthy(height)) and (render_type .. "-" .. height .. "p") or nil
        local ok = true
        if render_type == "panorama" then
          -- _is_valid_url: a request for the file, read no further than its start.
          local item = format_id or "None"
          local check = mmrl.proto_relative_url(format_url, "http:")
          if check:match("^https?://") then
            mmrl.report(video_id .. ": Checking " .. item .. " URL")
            local r, err = mmrl.fetch(check, { fatal = false, warn = false, max_bytes = 1, truncate = true })
            if not r then
              mmrl.report(video_id .. ": " .. item .. " URL is invalid, skipping: " .. tostring(err))
              ok = false
            end
          end
        end
        if ok then
          media[#media + 1] = { kind = "video", url = format_url, format_id = format_id,
            ext = mimetype and nonnull(mmrl.mimetype2ext(mimetype)) or nil,
            width = nonnull(mmrl.int_or_none(get(fmt, "width"))), height = height,
            vbr_kbps = nonnull(mmrl.int_or_none(get(fmt, "bit_rate"), 1000)) }
        end
      end
    end

    return {
      id = video_id,
      title = nonnull(mmrl.str_or_none(get(metadata, "title"))),
      media = media,
      thumbnail = nonnull(mmrl.url_or_none(get(metadata, "thumbnail"))),
      timestamp = nonnull(mmrl.unified_timestamp(get(metadata, "created"))),
      view_count = nonnull(mmrl.int_or_none(get(metadata, "view_count"))),
      duration = nonnull(mmrl.int_or_none(get(metadata, "duration"))),
    }
  end,
}
