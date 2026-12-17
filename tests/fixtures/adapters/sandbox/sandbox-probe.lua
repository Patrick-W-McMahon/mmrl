-- Fails if anything that reaches files, processes, native code or bytecode
-- is visible to adapters.
return {
  name = "sandbox-probe",
  hosts = { "sandbox.example.com" },
  extract = function(url)
    local leaked = {}
    for _, name in ipairs({ "io", "os", "package", "debug", "require", "dofile",
                            "loadfile", "load", "collectgarbage", "print" }) do
      if _G[name] ~= nil then
        leaked[#leaked + 1] = name
      end
    end
    if string.dump ~= nil then
      leaked[#leaked + 1] = "string.dump"
    end
    if #leaked > 0 then
      error("sandbox exposes " .. table.concat(leaked, ", "))
    end
    return { media = { { kind = "image", url = "https://sandbox.example.com/ok.png" } } }
  end,
}
