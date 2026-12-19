-- The members' part of the test site, for signing in. It mirrors the
-- LocalmembersIE class in tests/tools/ytdlp_plugins/localsite/
-- yt_dlp_plugins/extractor/localsite.py. Its pages are on 127.0.0.1, so it
-- is a site of its own. Signing in at its /login sets a session cookie.

local BASE = "http://127.0.0.1:18765"
local signed_in = false

local function id_of(url)
  return url and url:match("^http://127%.0%.0%.1:18765/members/(%w+)$")
end

return {
  name = "localmembers",
  hosts = { "127.0.0.1" },
  netrc_machine = "localmembers",

  login = function(username, password, url)
    mmrl.report("Signing in as " .. username)
    local form = "username=" .. username .. "&password=" .. (password or "")
    local answer = mmrl.fetch(BASE .. "/login", { method = "POST", body = form }).body
    if answer == "code" then
      local code = mmrl.twofactor("the code from your app")
      answer = mmrl.fetch(BASE .. "/login", { method = "POST", body = form .. "&code=" .. code }).body
    end
    if answer ~= "ok" then mmrl.fail("Wrong username, password or code", id_of(url)) end
    signed_in = true
  end,

  extract = function(url)
    local id = id_of(url)
    if not id then return nil end
    if not signed_in then
      mmrl.fail("This video is only available for registered users. " .. mmrl.login_hint(), id)
    end
    if id == "locked" then
      local password = mmrl.video_password()
      if not password then
        mmrl.fail("This video is protected by a password, use the --video-password option", id)
      end
      if password ~= "opensesame" then mmrl.fail("Wrong video password", id) end
    end
    return {
      id = id,
      title = "Members video " .. id,
      media = {
        { kind = "video", url = BASE .. "/media/" .. id .. ".mp4", format_id = "sd", ext = "mp4",
          vcodec = "avc1.42001E", acodec = "mp4a.40.2", width = 640, height = 360, bitrate_kbps = 600 },
      },
    }
  end,
}
