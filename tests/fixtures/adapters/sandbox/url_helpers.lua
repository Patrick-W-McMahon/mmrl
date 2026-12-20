-- Checks the URL helpers against what Python and yt-dlp gave for the same input.
-- The cases come from tests/tools/gen_url_vectors.py, served as a page.
-- Any mismatch raises an error that lists the first few.

local null = mmrl.null

local function show(v)
  if v == nil or v == null then return "nil" end
  if type(v) == "table" then
    local parts = {}
    for k, x in pairs(v) do parts[#parts + 1] = tostring(k) .. "=" .. show(x) end
    table.sort(parts)
    return "{" .. table.concat(parts, ",") .. "}"
  end
  if type(v) == "string" then return string.format("%q", v) end
  return tostring(v)
end

local function same(a, b)
  if a == null then a = nil end
  if b == null then b = nil end
  if type(a) == "table" and type(b) == "table" then
    for k, v in pairs(a) do
      if not same(v, b[k]) then return false end
    end
    for k, v in pairs(b) do
      if a[k] == nil and v ~= nil then return false end
    end
    return true
  end
  if type(a) == "number" and type(b) == "number" then return a == b and math.type(a) == math.type(b) end
  return a == b
end

local function arg(v)
  if v == null then return nil end
  return v
end

local function options(o)
  local out = {}
  for k, v in pairs(o) do
    if k == "default_none" then out.default = null else out[k] = v end
  end
  return out
end

local function call(fn, a)
  local f
  if fn:find("^urllib%.") then f = mmrl.urllib[fn:sub(8)] else f = mmrl[fn] end
  if fn == "format_field" then return f(a[1], a[2], a[3], options(a[4])) end
  if fn == "join_nonempty" then
    local values = {}
    for i, v in ipairs(a[1]) do values[i] = v end
    return f(values, a[2])
  end
  local n = 0
  for k in pairs(a) do if k > n then n = k end end
  local args = {}
  for i = 1, n do args[i] = arg(a[i]) end
  return f(table.unpack(args, 1, n))
end

return {
  name = "url_helpers",
  hosts = { "urls.example.com" },
  extract = function(url)
    local page = mmrl.fetch("https://urls.example.com/vectors.json")
    if page.status ~= 200 then error("vectors not found") end
    local cases = mmrl.json_decode(page.body).cases
    local bad = {}
    local function mismatch(i, case, what)
      bad[#bad + 1] = "case " .. i .. " " .. case.fn .. show(case.args) .. ": " .. what
    end
    for i, case in ipairs(cases) do
      local ok, result = pcall(call, case.fn, case.args)
      if case.error then
        if ok or result ~= case.error then
          mismatch(i, case, "expected error " .. show(case.error) .. ", got " ..
                   (ok and show(result) or "error " .. show(result)))
        end
      elseif not ok then
        mismatch(i, case, "raised " .. tostring(result))
      elseif not same(result, case.value) then
        mismatch(i, case, "expected " .. show(case.value) .. ", got " .. show(result))
      end
      if #bad >= 25 then break end
    end
    if #bad > 0 then error(#bad .. " mismatches:\n" .. table.concat(bad, "\n"), 0) end
    return { media = { { kind = "image", url = "https://urls.example.com/ok.png" } } }
  end,
}
