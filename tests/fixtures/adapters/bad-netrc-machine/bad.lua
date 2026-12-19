return {
  name = "bad-netrc-machine",
  hosts = { "example.com" },
  netrc_machine = "-starts-with-a-dash",
  login = function(username, password) end,
  extract = function(url) end,
}
