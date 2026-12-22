-- Clyp (clyp.it): audio clips from Clyp's API, with the WAV stream its page names, as yt-dlp's
-- ClypIE reads them.

local VALID = [[https?://(?:www\.)?clyp\.it/(?P<id>[a-z0-9]+)]]

local function is_table(x) return type(x) == "table" and x ~= mmrl.null end

local function val(x)
  if x == mmrl.null then return nil end
  return x
end

-- Python's truth test of a JSON value.
local function truthy(x)
  return x ~= nil and x ~= mmrl.null and x ~= false and x ~= "" and x ~= 0
    and not (type(x) == "table" and next(x) == nil)
end

return {
  name = "Clyp",
  hosts = { "clyp.it", "www.clyp.it" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local audio_id = m.id

    local token = (mmrl.parse_qs(url).token or {})[1]
    local api = "https://api.clyp.it/" .. audio_id
    if token and token ~= "" then api = mmrl.update_url_query(api, { { "token", token } }) end

    mmrl.report(audio_id .. ": Downloading JSON metadata")
    local r = mmrl.fetch(api, { require_ok = true, note = "Unable to download JSON metadata", video_id = audio_id })
    local metadata = mmrl.parse_json(r.body, audio_id)
    if not is_table(metadata) then metadata = {} end

    local formats = {}
    for _, secure in ipairs({ "", "Secure" }) do
      for _, ext in ipairs({ "Ogg", "Mp3" }) do
        local format_id = secure .. ext
        local format_url = metadata[format_id .. "Url"]
        if truthy(format_url) then
          formats[#formats + 1] = {
            url = format_url, format_id = format_id, vcodec = "none", acodec = ext:lower(), kind = "audio",
          }
        end
      end
    end

    mmrl.report(audio_id .. ": Downloading webpage")
    local page = mmrl.fetch(url, { require_ok = true, note = "Unable to download webpage", video_id = audio_id }).body
    local wav_url = mmrl.html_search_regex([[var\s*wavStreamUrl\s*=\s*["\'](?P<url>https?://[^\'"]+)]], page, "url",
      { default = mmrl.null })
    if wav_url ~= nil and wav_url ~= mmrl.null and wav_url ~= "" then
      formats[#formats + 1] = { url = wav_url, format_id = "wavStreamUrl", vcodec = "none", acodec = "wav", kind = "audio" }
    end

    local title = metadata.Title
    if title == nil then
      mmrl.fail(audio_id .. ": An extractor error has occurred. (caused by KeyError('Title'))", nil,
        { expected = false, bare = true })
    end
    local date = val(metadata.DateCreated)
    return {
      id = audio_id,
      title = val(title),
      description = val(metadata.Description),
      duration = mmrl.float_or_none(val(metadata.Duration)),
      timestamp = type(date) == "string" and mmrl.unified_timestamp(date) or nil,
      media = formats,
    }
  end,
}
