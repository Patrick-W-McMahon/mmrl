return {
  name = "fails",
  hosts = { "fails.example.com" },
  extract = function(url)
    error("the site changed its layout")
  end,
}
