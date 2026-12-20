-- Reddit posts (reddit.com/r/<sub>/comments/<id>/...), as yt-dlp's RedditIE reads them
-- from the post's .json listing: Reddit-hosted video (v.redd.it) with its HLS and DASH
-- manifests, galleries of videos in a text post, and links to other sites, which pass
-- the post's details on to the site's own adapter.
--
-- yt-dlp's fallback session request goes through browser impersonation, which mmrl does
-- not do: the request is sent as usual, after yt-dlp's warning for a missing target.
-- yt-dlp's last-resort subtitles (v.redd.it/<id>/wh_ben_en.vtt, checked only when the
-- host asks for subtitles) are not looked for.

local VALID = [[https?://(?:\w+\.)?reddit(?:media)?\.com/(?P<slug>(?:(?:r|user)/[^/]+/)?comments/(?P<id>[^/?#&]+))]]

local function tbl(v)
  if type(v) == "table" and v ~= mmrl.null then return v end
  return nil
end

local function str(v)
  if type(v) == "string" then return v end
  return nil
end

local function append(into, list)
  for _, v in ipairs(list or {}) do into[#into + 1] = v end
end

-- yt-dlp's _merge_subtitles: the lists of each language joined, without repeats.
local function merge_subtitles(into, from)
  for lang, list in pairs(from or {}) do
    local have = into[lang] or {}
    for _, sub in ipairs(list) do
      local seen = false
      for _, s in ipairs(have) do
        if s.url == sub.url then seen = true end
      end
      if not seen then have[#have + 1] = sub end
    end
    into[lang] = have
  end
end

-- yt-dlp's _is_logged_in: a reddit_session cookie that is not empty.
local function logged_in()
  local session = mmrl.get_cookies("https://www.reddit.com/").reddit_session
  return session ~= nil and session ~= ""
end

-- yt-dlp's raise_login_required: the reason and how to sign in.
local function login_required(text, video_id)
  mmrl.fail(text .. ". " .. mmrl.login_hint(), video_id)
end

-- _extract_m3u8_formats_and_subtitles / _extract_mpd_formats_and_subtitles with fatal=False.
local function manifest(kind, url, video_id, format_id)
  local note, errnote, parse
  if kind == "hls" then
    note, errnote, parse = "Downloading m3u8 information", "Failed to download m3u8 information", mmrl.m3u8_formats
  else
    note, errnote, parse = "Downloading MPD manifest", "Failed to download MPD manifest", mmrl.mpd_formats
  end
  mmrl.report(video_id .. ": " .. note)
  local r = mmrl.fetch(url, { fatal = false, note = errnote, video_id = video_id })
  if not r then return {}, {} end
  local formats, subs = parse(r.body, r.url, { id = format_id, ext = kind == "hls" and "mp4" or nil })
  return formats or {}, subs or {}
end

local function initialize()
  if not logged_in() then
    -- A 'loid' cookie lets the API answer without an account.
    mmrl.report("Setting up session via old reddit")
    mmrl.fetch("https://old.reddit.com/", { fatal = false, note = "Session request failed" })
  end
  -- Opt in to age-restricted subreddits, and to "gated" ones.
  mmrl.set_cookie("reddit.com", "over18", "1")
  local options = {}
  local raw = mmrl.get_cookies("https://www.reddit.com/")._options
  if raw then
    local ok, decoded = pcall(mmrl.json_decode, mmrl.urllib.unquote(raw))
    if ok and type(decoded) == "table" and decoded ~= mmrl.null and mmrl.json_encode(decoded):sub(1, 1) == "{" then
      options = decoded
    end
  end
  options.pref_gated_sr_optin = true
  mmrl.set_cookie("reddit.com", "_options", mmrl.urllib.quote(mmrl.json_encode(options)))
end

return {
  name = "Reddit",
  hosts = { "reddit.com", "*.reddit.com", "redditmedia.com", "*.redditmedia.com" },
  urls = { VALID },

  initialize = initialize,

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local slug, video_id = m.slug, m.id

    -- The fallback when the old reddit session request failed.
    if not logged_in() and not mmrl.get_cookies("https://www.reddit.com/").loid then
      mmrl.report(video_id .. ": Setting up session via shreddit")
      mmrl.fetch(mmrl.update_url_query("https://www.reddit.com/svc/shreddit/" .. slug, {
        { "seeker-session", "false" }, { "render-mode", "partial" }, { "referer", url },
      }), { fatal = false, note = "Session request failed", video_id = video_id, impersonate = true })
    end

    mmrl.report(video_id .. ": Downloading JSON metadata")
    local page = mmrl.fetch("https://www.reddit.com/" .. slug .. "/.json", {
      require_ok = true, expected_status = 403, note = "Unable to download JSON metadata", video_id = video_id,
    })
    local ok, data = pcall(mmrl.json_decode, page.body)
    if not ok then
      if logged_in() then mmrl.fail("Your IP address is unable to access the Reddit API", video_id) end
      login_required("Account authentication is required", video_id)
    end

    if type(data) == "table" and data.error == 403 then
      local reason = data.reason
      if reason == "quarantined" then
        login_required("Quarantined subreddit; an account that has opted in is required", video_id)
      elseif reason == "private" then
        login_required("Private subreddit; an account that has been approved is required", video_id)
      else
        mmrl.fail("HTTP Error 403 Forbidden; reason given: " .. mmrl.str_or_none(reason, "None"), video_id,
          { expected = false })
      end
    end

    data = data[1].data.children[1].data
    local video_url = data.url

    local thumbnails = {}
    local function add_thumbnail(src)
      src = tbl(src)
      if not src then return end
      local thumbnail_url = mmrl.url_or_none(src.url)
      if not thumbnail_url then return end
      thumbnails[#thumbnails + 1] = {
        url = mmrl.html_unescape(thumbnail_url),
        width = mmrl.int_or_none(src.width),
        height = mmrl.int_or_none(src.height),
        http_headers = { Accept = "*/*" },
      }
    end
    local preview = tbl(data.preview)
    for _, image in ipairs(preview and tbl(preview.images) or {}) do
      if tbl(image) then
        add_thumbnail(image.source)
        for _, resolution in ipairs(tbl(image.resolutions) or {}) do add_thumbnail(resolution) end
      end
    end

    local over_18 = data.over_18
    local info = {
      thumbnails = thumbnails,
      age_limit = (over_18 == true and 18) or (over_18 == false and 0) or nil,
      title = str(data.title) and mmrl.truncate_string(data.title, 72) or nil,
      alt_title = str(data.title),
      description = str(data.selftext) ~= "" and str(data.selftext) or nil,
      timestamp = mmrl.float_or_none(data.created_utc),
      uploader = str(data.author),
      channel_id = str(data.subreddit),
      like_count = mmrl.int_or_none(data.ups),
      dislike_count = mmrl.int_or_none(data.downs),
      comment_count = mmrl.int_or_none(data.num_comments),
    }
    local function with_info(t)
      for k, v in pairs(info) do
        if t[k] == nil then t[k] = v end
      end
      return t
    end

    local parsed = mmrl.urllib.urlparse(video_url)

    -- Embeds in a text post; otherwise the post would point back to itself.
    if parsed.netloc:find("reddit.com", 1, true) and parsed.path:find("/" .. video_id .. "/", 1, true) then
      local entries = {}
      for _, key in ipairs(mmrl.keys(tbl(data.media_metadata) or {})) do
        local media = tbl(data.media_metadata[key])
        if media and media.id and media.id ~= "" and media.id ~= mmrl.null and media.e == "RedditVideo" then
          local formats = {}
          if str(media.hlsUrl) and media.hlsUrl ~= "" then
            append(formats, (manifest("hls", mmrl.html_unescape(media.hlsUrl), video_id, "hls")))
          end
          if str(media.dashUrl) and media.dashUrl ~= "" then
            append(formats, (manifest("dash", mmrl.html_unescape(media.dashUrl), video_id, "dash")))
          end
          if #formats > 0 then
            entries[#entries + 1] = with_info({ id = media.id, display_id = video_id, media = formats })
          end
        end
      end
      if #entries > 0 then
        return with_info({ type = "playlist", id = video_id, entries = entries })
      end
      mmrl.raise_no_formats("No media found", video_id)
      return with_info({ id = video_id, media = {} })
    end

    -- Media hosted on Reddit, in the post or the post it crossposts.
    local reddit_video
    local sources = { data }
    for _, parent in ipairs(tbl(data.crosspost_parent_list) or {}) do sources[#sources + 1] = parent end
    for _, source in ipairs(sources) do
      for _, field in ipairs({ "secure_media", "media" }) do
        local holder = tbl(source) and tbl(source[field])
        if not reddit_video and holder and holder.reddit_video ~= nil and holder.reddit_video ~= mmrl.null then
          reddit_video = holder.reddit_video
        end
      end
    end

    if reddit_video then
      local dash_url = str(reddit_video.dash_url) and mmrl.html_unescape(reddit_video.dash_url) or nil
      local hls_url = str(reddit_video.hls_url) and mmrl.html_unescape(reddit_video.hls_url) or nil

      local display_id = video_id
      video_id = mmrl.search_regex([[https?://v\.redd\.it/(?P<id>[^/?#&]+)]], reddit_video.fallback_url,
        "video_id", { default = display_id })

      dash_url = (dash_url ~= nil and dash_url ~= "") and dash_url or ("https://v.redd.it/" .. video_id .. "/DASHPlaylist.mpd")
      hls_url = (hls_url ~= nil and hls_url ~= "") and hls_url or ("https://v.redd.it/" .. video_id .. "/HLSPlaylist.m3u8")
      -- Ask for the subtitles too: f=<kind>,subsAll, and hd when the playlist names no kind.
      local f = (mmrl.parse_qs(hls_url).f or {})[1]
      hls_url = mmrl.update_url_query(hls_url, { f = (f and f ~= "") and (f .. ",subsAll") or "hd,subsAll" })

      local formats = { {
        kind = "video",
        url = mmrl.html_unescape(reddit_video.fallback_url),
        height = mmrl.int_or_none(reddit_video.height),
        width = mmrl.int_or_none(reddit_video.width),
        bitrate_kbps = mmrl.int_or_none(reddit_video.bitrate_kbps),
        acodec = "none",
        vcodec = "h264",
        ext = "mp4",
        format_id = "fallback",
        format_note = "DASH video, mp4_dash",
      } }
      local hls_formats, subtitles = manifest("hls", hls_url, display_id, "hls")
      append(formats, hls_formats)
      local dash_formats, dash_subs = manifest("dash", dash_url, display_id, "dash")
      append(formats, dash_formats)
      merge_subtitles(subtitles, dash_subs)

      return with_info({
        id = video_id,
        display_id = display_id,
        media = formats,
        subtitles = subtitles,
        duration = mmrl.int_or_none(reddit_video.duration),
      })
    end

    if parsed.netloc == "v.redd.it" then
      mmrl.raise_no_formats("This video is processing", video_id)
      local parts = {}
      for part in (parsed.path .. "/"):gmatch("([^/]*)/") do parts[#parts + 1] = part end
      return with_info({ id = parts[2], display_id = video_id, media = {} })
    end

    -- Hosted elsewhere: that site's adapter takes over, with the post's details.
    return with_info({ type = "url", transparent = true, url = video_url, display_id = video_id })
  end,
}
