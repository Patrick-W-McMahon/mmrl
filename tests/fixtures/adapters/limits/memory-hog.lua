return {
  name = "memory-hog",
  hosts = { "hog.example.com" },
  extract = function(url)
    local t = {}
    for i = 1, 100000000 do
      t[i] = string.rep("x", 1024) .. i
    end
  end,
}
