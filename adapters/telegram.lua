-- Telegram (t.me): videos in a public channel's post, read from the post's embed frame, as yt-dlp's
-- TelegramEmbedIE reads them. A post with more than one video is a playlist.

local VALID = [[https?://t\.me/(?P<channel_id>[^/]+)/(?P<id>\d+)]]

-- clean_html of the element with the class, its new lines made spaces, or nothing.
local function clean_text(html_class, html)
  local element = mmrl.get_element_by_class(html_class, html)
  if element == nil or element == mmrl.null then return nil end
  local text = mmrl.clean_html(element)
  if text == nil or text == mmrl.null or text == "" then return nil end
  return (text:gsub("\n", " "))
end

local function search(pattern, text, name)
  local v = mmrl.search_regex(pattern, text, name, { fatal = false })
  if v == mmrl.null then return nil end
  return v
end

return {
  name = "telegram:embed",
  key = "TelegramEmbed",
  hosts = { "t.me" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local channel_id, msg_id = m.channel_id, m.id

    mmrl.report(msg_id .. ": Downloading embed frame")
    local r = mmrl.fetch(mmrl.update_url_query(url, { { "embed", "1" }, { "single", {} } }), {
      require_ok = true, note = "Unable to download webpage", video_id = msg_id,
    })
    local embed = r.body

    local description = clean_text("tgme_widget_message_text", embed)
    local channel = clean_text("tgme_widget_message_author", embed)
    local time = search([[<time[^>]*datetime="([^"]*)"]], embed, "timestamp")
    local timestamp = time and mmrl.unified_timestamp(time) or nil
    if timestamp == mmrl.null then timestamp = nil end

    local videos = {}
    for _, video in ipairs(mmrl.re_findall([[<a class="tgme_widget_message_video_player(?s:.+?)</time>]], embed)) do
      local video_url = search([[<video[^>]+src="([^"]+)"]], video, "video URL")
      local webpage_url = search([[<a class="tgme_widget_message_video_player[^>]+href="([^"]+)"]], video, "webpage URL")
      if video_url and video_url ~= "" and webpage_url and webpage_url ~= "" then
        local duration = search([[<time[^>]+duration[^>]*>([\d:]+)</time>]], video, "duration")
        if duration then duration = mmrl.parse_duration(duration) end
        if duration == mmrl.null then duration = nil end
        local thumbnail = search([[tgme_widget_message_video_thumb"[^>]+background-image:url\('([^']+)'\)]], video, "thumbnail")
        videos[#videos + 1] = {
          id = mmrl.url_basename(webpage_url),
          webpage_url = mmrl.update_url_query(webpage_url, { { "single", "True" } }),
          duration = duration,
          thumbnail = thumbnail,
          media = { { url = video_url, ext = "mp4", kind = "video" } },
          title = description or "",
          description = description,
          channel = channel,
          channel_id = channel_id,
          timestamp = timestamp,
        }
      end
    end

    local playlist_id
    if #videos > 1 and mmrl.parse_qs(url, { keep_blank_values = true }).single == nil then
      playlist_id = channel_id .. "-" .. msg_id
    end

    if playlist_id and mmrl.yes_playlist(playlist_id, msg_id) then
      return {
        type = "playlist",
        id = playlist_id,
        title = channel and (channel .. " " .. msg_id) or nil,
        description = description,
        entries = videos,
      }
    end
    for _, v in ipairs(videos) do
      if v.id == msg_id then return v end
    end
    mmrl.returned_nothing()
  end,
}
