-- Checks the page helpers against what yt-dlp gave for the same input.
-- The cases come from tests/tools/gen_helper_vectors.py, served as a page.
-- Any mismatch raises an error that lists the first few.

local null = mmrl.null

local function lua_value(v)
  if v == null then return nil end
  if type(v) == "table" then
    if v.float then
      if v.float == "inf" then return math.huge end
      if v.float == "-inf" then return -math.huge end
      return 0 / 0
    end
    local out = {}
    for k, x in pairs(v) do out[k] = lua_value(x) end
    return out
  end
  return v
end

-- Python's call options as the Lua helpers take them.
local function options(o)
  local out = {}
  for k, v in pairs(o) do
    if k == "default_none" then
      out.default = null
    else
      out[k] = lua_value(v)
    end
  end
  return out
end

local function same(a, b)
  if a == null then a = nil end
  if b == null then b = nil end
  if type(a) == "number" and type(b) == "number" then
    if a ~= a then return b ~= b end
    return a == b and math.type(a) == math.type(b)
  end
  if type(a) == "table" and type(b) == "table" then
    for k, v in pairs(a) do
      if not same(v, b[k]) then return false end
    end
    for k, v in pairs(b) do
      if a[k] == nil and v ~= null then return false end
    end
    return true
  end
  return a == b
end

local function show(v)
  if type(v) == "table" then
    local parts = {}
    for k, x in pairs(v) do parts[#parts + 1] = tostring(k) .. "=" .. show(x) end
    table.sort(parts)
    return "{" .. table.concat(parts, ",") .. "}"
  end
  if type(v) == "string" then return string.format("%q", v) end
  if math.type(v) == "float" then return string.format("%.17g(f)", v) end
  return tostring(v)
end

local SEARCH = {
  search_regex = true, html_search_regex = true, og_search_property = true, html_search_meta = true,
  search_json = true,
}

local function call(fn, a)
  local f = mmrl[fn == "unescape_html" and "html_unescape" or fn]
  if fn == "search_json_ld" then
    return f(a[1], a[2], options(a[3]))
  end
  if fn == "parse_json" then
    local o = options(a[2])
    return f(a[1], o.video_id, o)
  end
  if fn == "merge_dicts" then
    return f(table.unpack(lua_value(a[1])))
  end
  if fn == "smuggle_url" then return f(a[1], a[2]) end
  if fn == "unsmuggle_url" then return f(a[1], lua_value(a[2])) end
  if fn == "b64decode" then
    return (f(a[1], a[2]):gsub(".", function(c) return string.format("%02x", c:byte()) end))
  end
  if fn == "qualities" then return f(a[1])(lua_value(a[2])) end
  if fn == "unified_strdate" or fn == "unified_timestamp" or fn == "parse_iso8601" then
    return f(lua_value(a[1]), lua_value(a[2]), lua_value(a[3]))
  end
  if SEARCH[fn] then
    return f(lua_value(a[1]), lua_value(a[2]), lua_value(a[3]), options(a[4]))
  end
  if fn:find("^og_") or fn == "html_extract_title" then
    return f(lua_value(a[1]), options(a[2]))
  end
  if fn == "js_to_json" then
    return f(a[1], lua_value(a[2]), a[3] and { strict = true } or nil)
  end
  if fn == "mimetype2ext" then
    if #a < 2 then return f(lua_value(a[1])) end
    return f(lua_value(a[1]), a[2] == null and null or a[2])
  end
  local second = a[2]
  if type(second) == "table" then second = options(second) else second = lua_value(second) end
  return f(lua_value(a[1]), second)
end

-- What yt-dlp's warning says, without the JSON reader's own error text.
local function warning_text(w)
  return (w:gsub(" %- Failed to parse JSON: .*$", " - Failed to parse JSON"))
end

return {
  name = "page_helpers",
  hosts = { "pagehelpers.example.com" },
  extract = function(url)
    local page = mmrl.fetch("https://pagehelpers.example.com/vectors.json")
    if page.status ~= 200 then error("vectors not found") end
    local cases = mmrl.json_decode(page.body).cases

    local warnings, failed = {}, nil
    local real_warn, real_fail = mmrl.warn, mmrl.fail
    mmrl.warn = function(text) warnings[#warnings + 1] = text end
    mmrl.fail = function(text) failed = text; error(failed, 0) end

    local bad = {}
    local function mismatch(i, case, what)
      bad[#bad + 1] = "case " .. i .. " " .. case.fn .. show(lua_value(case.args)) .. ": " .. what
    end

    for i, case in ipairs(cases) do
      warnings, failed = {}, nil
      local result = table.pack(pcall(call, case.fn, case.args))
      local ok = table.remove(result, 1)
      result.n = result.n - 1
      if case.error then
        if ok or failed ~= case.error then
          mismatch(i, case, "expected error " .. show(case.error) .. ", got " ..
                   (ok and show(result[1]) or show(failed or result[1])))
        end
      elseif not ok then
        -- Where yt-dlp raises, a helper may raise too (js_to_json does) or give nil.
        if not case.raises then mismatch(i, case, "raised " .. tostring(failed or result[1])) end
      elseif case.raises then
        if result[1] ~= nil then mismatch(i, case, "expected nil, got " .. show(result[1])) end
      elseif case.values then
        local want = lua_value(case.values)
        for j = 1, #case.values do
          if not same(result[j], want[j]) then
            mismatch(i, case, "value " .. j .. " expected " .. show(want[j]) .. ", got " .. show(result[j]))
          end
        end
      else
        local want = lua_value(case.value)
        if not same(result[1], want) then
          mismatch(i, case, "expected " .. show(want) .. ", got " .. show(result[1]))
        end
      end
      local want_warnings = case.warnings or {}
      local ws = {}
      for j, w in ipairs(warnings) do ws[j] = warning_text(w) end
      local wanted = {}
      for j, w in ipairs(want_warnings) do wanted[j] = warning_text(w) end
      if not same(ws, wanted) then
        mismatch(i, case, "warnings " .. show(wanted) .. ", got " .. show(ws))
      end
      if #bad >= 25 then break end
    end
    mmrl.warn, mmrl.fail = real_warn, real_fail

    if #bad > 0 then error(#bad .. " mismatches:\n" .. table.concat(bad, "\n"), 0) end
    return { media = { { kind = "image", url = "https://pagehelpers.example.com/ok.png" } } }
  end,
}
