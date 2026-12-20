-- Checks the HTML element helpers against what yt-dlp gave for the same input.
-- The cases come from tests/tools/gen_element_vectors.py, served as a page.
-- Any mismatch raises an error that lists the first few.

local null = mmrl.null

local function show(v)
  if v == nil or v == null then return "nil" end
  if type(v) == "table" then
    local parts = {}
    for i, x in ipairs(v) do parts[i] = show(x) end
    return "[" .. table.concat(parts, ",") .. "]"
  end
  return string.format("%q", v)
end

local function same(a, b)
  if a == null then a = nil end
  if b == null then b = nil end
  if type(a) == "table" and type(b) == "table" then
    if #a ~= #b then return false end
    for i = 1, #a do
      if not same(a[i], b[i]) then return false end
    end
    return true
  end
  return a == b
end

-- extract_attributes as the generator writes it: sorted "name=value" lines.
local function attribute_lines(attrs)
  local out = {}
  for k, v in pairs(attrs) do out[#out + 1] = v == null and k or k .. "=" .. v end
  table.sort(out)
  return out
end

local function call(fn, a)
  if fn == "extract_attributes" then return attribute_lines(mmrl.extract_attributes(a[1])) end
  if fn == "get_element_text_and_html_by_tag" then
    return { mmrl.get_element_text_and_html_by_tag(a[1], a[2]) }
  end
  local f = mmrl[fn]
  local last = a[#a]
  if type(last) == "table" then
    local args = { table.unpack(a, 1, #a - 1) }
    args[#args + 1] = last
    return f(table.unpack(args))
  end
  return f(table.unpack(a))
end

return {
  name = "html_elements",
  hosts = { "elements.example.com" },
  extract = function(url)
    local page = mmrl.fetch("https://elements.example.com/vectors.json")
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
    return { media = { { kind = "image", url = "https://elements.example.com/ok.png" } } }
  end,
}
