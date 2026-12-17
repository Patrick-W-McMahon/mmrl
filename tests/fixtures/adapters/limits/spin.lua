-- Tries to swallow the instruction limit with pcall. MMRL must still stop it.
return {
  name = "spin",
  hosts = { "spin.example.com" },
  extract = function(url)
    while true do
      pcall(function()
        while true do end
      end)
    end
  end,
}
