return {
  name = "fetch-loop",
  hosts = { "loop.example.com" },
  extract = function(url)
    for i = 1, 100 do
      mmrl.fetch("https://loop.example.com/page/" .. i)
    end
  end,
}
