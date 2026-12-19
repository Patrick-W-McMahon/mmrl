-- Signs in with whatever it is given, for discover_test.c's sign-in checks.
local seen = "not signed in"
local logins = 0

return {
  name = "login",
  hosts = { "login.example" },
  netrc_machine = "login",

  login = function(username, password, url)
    logins = logins + 1
    mmrl.report("Signing in as " .. username)
    if username == "bad" then mmrl.fail("Wrong password", url:match("/v/(%w+)$")) end
    local code = username == "tfa" and mmrl.twofactor() or "-"
    seen = username .. ":" .. (password or "") .. ":" .. code
  end,

  extract = function(url)
    local id = url:match("^https://login%.example/v/(%w+)$")
    if not id then return nil end
    mmrl.warn("a warning", id)
    return {
      id = id,
      title = seen .. ":" .. (mmrl.video_password() or "") .. ":" .. logins,
      media = { { kind = "video", url = "https://login.example/" .. id .. ".mp4", ext = "mp4" } },
    }
  end,
}
