-- Podbay (podbay.fm/p/<show>/e/<number>): podcast episodes from the Next.js data of the episode's page, as yt-dlp's
-- PodbayFMIE reads them.

local VALID = [[https?://podbay\.fm/p/[^/?#]+/e/(?P<id>\d+)]]

-- Python's obj[k] on JSON: a KeyError becomes yt-dlp's extractor error.
local function key(obj, k, id)
  if type(obj) ~= "table" or obj == mmrl.null or obj[k] == nil then
    mmrl.fail(id .. ": An extractor error has occurred. (caused by KeyError(" .. "'" .. k .. "'" .. "))", nil,
      { expected = false, bare = true })
  end
  return obj[k]
end

local function is_str(v) return type(v) == "string" end

-- traverse_obj's {func}: the function's value, or nothing where it raises.
local function try(f, v)
  local ok, r = pcall(f, v)
  if ok and r ~= mmrl.null then return r end
  return nil
end

-- result_from_props: what an episode's props say, as yt-dlp's podbayfm.py reads them.
local function result_from_props(props)
  local r = { ext = "mp3", vcodec = "none" }
  if type(props) ~= "table" or props == mmrl.null or #props > 0 then props = {} end
  if is_str(props._id) then r.id = props._id end
  if is_str(props.title) then r.title = props.title end
  r.url = try(mmrl.url_or_none, props.mediaURL)
  r.description = try(mmrl.clean_html, props.description)
  local image = try(mmrl.jwt_decode_hs256, props.image)
  if type(image) == "table" and #image == 0 then r.thumbnail = try(mmrl.url_or_none, image.url) end
  r.timestamp = try(mmrl.int_or_none, props.timestamp)
  r.duration = try(mmrl.int_or_none, props.duration)
  return r
end

local function as_result(r)
  local media_url = r.url
  r.url, r.ext, r.vcodec = nil, nil, nil
  r.single_format = true
  r.media = { { url = media_url, ext = "mp3", vcodec = "none", kind = "audio" } }
  return r
end

return {
  name = "PodbayFM",
  hosts = { "podbay.fm" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local episode_id = m.id
    mmrl.report(episode_id .. ": Downloading webpage")
    local webpage = mmrl.fetch(url, { require_ok = true, note = "Unable to download webpage", video_id = episode_id }).body
    local data = mmrl.search_nextjs_data(webpage, episode_id)
    local episode = key(key(key(data, "props", episode_id), "pageProps", episode_id), "episode", episode_id)
    return as_result(result_from_props(episode))
  end,
}
