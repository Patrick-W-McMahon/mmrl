-- The page helpers every adapter gets, as yt-dlp's InfoExtractor and utils
-- give them to its site code: search_regex and its kin, Open Graph and meta
-- tags, JSON in a page, and the number and duration readers. They are built
-- on mmrl.re_search and the other regular expression functions, so a pattern
-- copied from yt-dlp finds the same text. This file runs in each adapter's
-- sandbox before the adapter's own file.

local mmrl = mmrl
local re_search, re_match, re_fullmatch, re_sub, re_escape =
    mmrl.re_search, mmrl.re_match, mmrl.re_fullmatch, mmrl.re_sub, mmrl.re_escape
local py_int, py_float, strip = mmrl._py_int, mmrl._py_float, mmrl._py_strip
local py_lower, unescape_attr = mmrl._py_lower, mmrl._unescape_attr
mmrl._py_int, mmrl._py_float, mmrl._py_strip = nil, nil, nil
mmrl._py_lower, mmrl._unescape_attr = nil, nil
local py_str, py_repr, utf8_replace = mmrl._py_str, mmrl._py_repr, mmrl._utf8_replace
mmrl._py_str, mmrl._py_repr, mmrl._utf8_replace = nil, nil, nil
local null = mmrl.null
-- yt-dlp raises these errors without expected=True, so they ask the user to report them.
local UNEXPECTED = { expected = false }
local type, pairs, ipairs, error, pcall, tostring = type, pairs, ipairs, error, pcall, tostring
local math_type, floor, tointeger = math.type, math.floor, math.tointeger
local unpack, concat = table.unpack, table.concat

local function sub(pattern, repl, text, flags)
  return (re_sub(pattern, repl, text, 0, flags))
end

local function copy(t)
  local out = {}
  if t then
    for k, v in pairs(t) do out[k] = v end
  end
  return out
end

-- ---- Text ----

-- clean_html: tags out, <br> and paragraph breaks as new lines, entities read.
function mmrl.clean_html(html)
  if type(html) ~= 'string' then return nil end
  html = sub([[\s+]], ' ', html)
  html = sub([[(?u)\s?<\s?br\s?/?\s?>\s?]], '\n', html)
  html = sub([[(?u)<\s?/\s?p\s?>\s?<\s?p[^>]*>]], '\n', html)
  html = sub('<.*?>', '', html)
  html = mmrl.html_unescape(html)
  return strip(html)
end

function mmrl.strip_or_none(v, default)
  if type(v) == 'string' then return strip(v) end
  return default
end

function mmrl.url_or_none(url)
  if type(url) ~= 'string' or url == '' then return nil end
  url = strip(url)
  if re_match([[(?:(?:https?|rtm(?:pt?[es]?|fp)|ftps?|wss?):)?//]], url) then return url end
  return nil
end

local KNOWN_EXTENSIONS = {}
for _, ext in ipairs({
  '3g2', '3gp', 'f4v', 'mk3d', 'divx', 'mpg', 'ogv', 'm4v', 'wmv', 'avi', 'flv', 'mkv', 'mov', 'mp4', 'webm',
  'aac', 'ape', 'asf', 'f4a', 'f4b', 'm4b', 'm4r', 'oga', 'ogx', 'spx', 'vorbis', 'wma', 'weba',
  'aiff', 'alac', 'flac', 'm4a', 'mka', 'mp3', 'ogg', 'opus', 'wav', 'f4f', 'f4m', 'm3u8', 'smil', 'mpd',
}) do
  KNOWN_EXTENSIONS[ext] = true
end

function mmrl.determine_ext(url, default_ext)
  if default_ext == nil then default_ext = 'unknown_video' end
  if type(url) ~= 'string' or not url:find('.', 1, true) then return default_ext end
  local guess = url:match('^[^?]*'):match('[^.]*$')
  if re_match('^[A-Za-z0-9]+$', guess) then return guess end
  local trimmed = guess:match('^(.-)/*$')
  if KNOWN_EXTENSIONS[trimmed] then return trimmed end
  return default_ext
end

-- ---- Numbers ----

-- Python's round(): halves go to the even neighbour.
local function py_round(x)
  local f = floor(x)
  local d = x - f
  if d > 0.5 or (d == 0.5 and f % 2 == 1) then f = f + 1 end
  return tointeger(f) or f
end

-- The second argument is either the scale or a table of scale, invscale, default and base.
local function number_options(scale)
  if type(scale) == 'table' then return scale end
  return {scale = scale}
end

local function inverse(scale)
  local q = 1 / scale
  q = q >= 0 and floor(q) or -floor(-q)
  return tointeger(q) or q
end

function mmrl.int_or_none(v, options)
  local o = number_options(options)
  local scale, invscale = o.scale or 1, o.invscale or 1
  if invscale == 1 and scale < 1 then
    invscale, scale = inverse(scale), 1
  end
  local n = py_int(v, o.base)
  if n == nil then return o.default end
  return n * invscale // scale
end

function mmrl.float_or_none(v, options)
  local o = number_options(options)
  if v == nil or v == null then return o.default end
  local scale, invscale = o.scale or 1, o.invscale or 1
  if invscale == 1 and scale < 1 then
    invscale, scale = inverse(scale), 1
  end
  local f = py_float(v)
  if f == nil then return o.default end
  return f * invscale / scale
end

function mmrl.str_to_int(v)
  -- Python's bool is an int, so True and False come back as they are.
  if math_type(v) == 'integer' or type(v) == 'boolean' then return v end
  if type(v) == 'string' then return mmrl.int_or_none(sub([=[[,\.\+]]=], '', v)) end
  return nil
end

-- lookup_unit_table: a number and the first unit of the table that follows it.
local function lookup_unit_table(units, s, strict)
  local num_re = strict and [[\d+(?:\.\d+)?]] or [[\d+(?:[,.]\d+)?]]
  if not units.pattern then
    local names = {}
    units.map = {}
    for i, u in ipairs(units) do
      names[i] = re_escape(u[1])
      units.map[u[1]] = u[2]
    end
    units.names = concat(names, '|')
  end
  local pattern = '(?P<num>' .. num_re .. [[)\s*(?P<unit>]] .. units.names .. [[)\b]]
  local m = (strict and re_fullmatch or re_match)(pattern, s)
  if not m then return nil end
  local num = py_float((m.num:gsub(',', '.')))
  return py_round(num * units.map[m.unit])
end

local COUNT_UNITS = {
  {'k', 1000}, {'K', 1000}, {'m', 1000 ^ 2}, {'M', 1000 ^ 2}, {'kk', 1000 ^ 2}, {'KK', 1000 ^ 2},
  {'b', 1000 ^ 3}, {'B', 1000 ^ 3},
}

function mmrl.parse_count(s)
  if type(s) ~= 'string' then return nil end
  s = strip(sub([[^[^\d]+\s]], '', s))
  if re_match([[^[\d,.]+$]], s) then return mmrl.str_to_int(s) end
  local ret = lookup_unit_table(COUNT_UNITS, s)
  if ret ~= nil then return ret end
  local m = re_match([[([\d,.]+)(?:$|\s)]], s)
  if m then return mmrl.str_to_int(m[1]) end
  return nil
end

local FILESIZE_UNITS = {}
do
  local function add(name, value) FILESIZE_UNITS[#FILESIZE_UNITS + 1] = {name, value} end
  add('B', 1)
  add('b', 1)
  add('bytes', 1)
  local prefixes = {
    {'K', 'k', 'kilo', 'kibi'}, {'M', 'm', 'mega', 'mebi'}, {'G', 'g', 'giga', 'gibi'}, {'T', 't', 'tera', 'tebi'},
    {'P', 'p', 'peta', 'pebi'}, {'E', 'e', 'exa', 'exbi'}, {'Z', 'z', 'zetta', 'zebi'}, {'Y', 'y', 'yotta', 'yobi'},
  }
  for i, p in ipairs(prefixes) do
    local si, bin = 1000 ^ i, 1024 ^ i
    if i <= 6 then si, bin = tointeger(si), tointeger(bin) end
    add(p[1] .. 'iB', bin)
    add(p[1] .. 'B', si)
    add(p[2] .. 'B', bin)
    add(p[1] .. 'b', si)
    add(p[2] .. 'b', si)
    add(p[3] .. 'bytes', si)
    add(p[4] .. 'bytes', bin)
  end
end

function mmrl.parse_filesize(s)
  if type(s) ~= 'string' then return nil end
  return lookup_unit_table(FILESIZE_UNITS, s)
end

local DURATION_CLOCK = [[(?x)
            (?P<before_secs>
                (?:(?:(?P<days>[0-9]+):)?(?P<hours>[0-9]+):)?(?P<mins>[0-9]+):)?
            (?P<secs>(?(before_secs)[0-9]{1,2}|[0-9]+))
            (?P<ms>[.:][0-9]+)?Z?$
        ]]
local DURATION_WORDS = [[(?ix)(?:P?
                (?:
                    [0-9]+\s*y(?:ears?)?,?\s*
                )?
                (?:
                    [0-9]+\s*m(?:onths?)?,?\s*
                )?
                (?:
                    [0-9]+\s*w(?:eeks?)?,?\s*
                )?
                (?:
                    (?P<days>[0-9]+)\s*d(?:ays?)?,?\s*
                )?
                T)?
                (?:
                    (?P<hours>[0-9]+)\s*h(?:(?:ou)?rs?)?,?\s*
                )?
                (?:
                    (?P<mins>[0-9]+)\s*m(?:in(?:ute)?s?)?,?\s*
                )?
                (?:
                    (?P<secs>[0-9]+)(?P<ms>\.[0-9]+)?\s*s(?:ec(?:ond)?s?)?\s*
                )?Z?$]]
local DURATION_UNITS = [[(?i)(?:(?P<hours>[0-9.]+)\s*(?:hours?)|(?P<mins>[0-9.]+)\s*(?:mins?\.?|minutes?)\s*)Z?$]]

function mmrl.parse_duration(s)
  if type(s) ~= 'string' then return nil end
  s = strip(s)
  if s == '' then return nil end
  local days, hours, mins, secs, ms
  local m = re_match(DURATION_CLOCK, s) or re_match(DURATION_WORDS, s)
  if m then
    days, hours, mins, secs, ms = m.days, m.hours, m.mins, m.secs, m.ms
  else
    m = re_match(DURATION_UNITS, s)
    if not m then return nil end
    hours, mins = m.hours, m.mins
  end
  if ms then ms = (ms:gsub(':', '.')) end
  local total = 0
  for _, part in ipairs({{days, 86400}, {hours, 3600}, {mins, 60}, {secs, 1}, {ms, 1}}) do
    local text = part[1]
    local value = 0.0
    if text ~= nil and text ~= '' then
      value = py_float(text)
      if value == nil then return nil end
    end
    total = total + value * part[2]
  end
  if total == floor(total) then return tointeger(total) or total end
  return total
end

-- ---- Searching pages ----

local function search(patterns, text, flags)
  if type(text) ~= 'string' then return nil end
  if type(patterns) == 'string' then return (re_search(patterns, text, flags)) end
  for _, p in ipairs(patterns) do
    local m = re_search(p, text, flags)
    if m then return m end
  end
  return nil
end

local function not_found(name, o)
  if o.default ~= nil then
    if o.default == null then return nil end
    return o.default
  end
  if o.fatal == nil or o.fatal then
    mmrl.fail('Unable to extract ' .. tostring(name), o.video_id, UNEXPECTED)
  end
  -- yt-dlp's warning names no video, though its error does.
  mmrl.warn('unable to extract ' .. tostring(name), nil, { report = true })
  return nil
end

-- _search_regex: the first group that took part, or the group or groups named.
function mmrl.search_regex(pattern, text, name, options)
  local o = options or {}
  local m = search(pattern, text, o.flags)
  if not m then return not_found(name, o) end
  local group = o.group
  if group == nil then
    local first
    for k in pairs(m) do
      if math_type(k) == 'integer' and k >= 1 and (first == nil or k < first) then first = k end
    end
    if first == nil then error('mmrl.search_regex: no group of the pattern took part in the match', 2) end
    return m[first]
  elseif type(group) == 'table' then
    local out = {}
    for i, g in ipairs(group) do out[i] = m[g] end
    return unpack(out, 1, #group)
  end
  return m[group]
end

local function clean(v)
  if type(v) == 'string' then return mmrl.clean_html(v) end
  return v
end

function mmrl.html_search_regex(pattern, text, name, options)
  if options and type(options.group) == 'table' then
    local out = table.pack(mmrl.search_regex(pattern, text, name, options))
    for i = 1, out.n do out[i] = clean(out[i]) end
    return unpack(out, 1, out.n)
  end
  return clean(mmrl.search_regex(pattern, text, name, options))
end

local function og_regexes(prop)
  local content_re = [[content=(?:"([^"]+?)"|'([^']+?)'|\s*([^\s"'=<>`]+?)(?=\s|/?>))]]
  local p, sep = re_escape(prop), '(?:&#x3A;|[:-])'
  local property_re = [[(?:name|property)=(?:'og]] .. sep .. p .. [['|"og]] .. sep .. p .. [["|\s*og]] .. sep .. p ..
                      [[\b)]]
  return {
    '<meta[^>]+?' .. property_re .. '[^>]+?' .. content_re,
    '<meta[^>]+?' .. content_re .. '[^>]+?' .. property_re,
  }
end

local function append_all(list, items)
  for _, v in ipairs(items) do list[#list + 1] = v end
  return list
end

function mmrl.og_search_property(prop, html, name, options)
  local props = type(prop) == 'table' and prop or {prop}
  if name == nil then name = 'OpenGraph ' .. tostring(props[1]) end
  local regexes = {}
  for _, p in ipairs(props) do append_all(regexes, og_regexes(p)) end
  local o = copy(options)
  o.flags = 's'
  local escaped = mmrl.search_regex(regexes, html, name, o)
  if type(escaped) ~= 'string' then return escaped end
  return mmrl.html_unescape(escaped)
end

function mmrl.og_search_thumbnail(html, options)
  local o = copy(options)
  o.fatal = false
  return mmrl.og_search_property('image', html, 'thumbnail URL', o)
end

function mmrl.og_search_description(html, options)
  local o = copy(options)
  o.fatal = false
  return mmrl.og_search_property('description', html, nil, o)
end

function mmrl.og_search_title(html, options)
  local o = copy(options)
  if o.fatal == nil then o.fatal = false end
  return mmrl.og_search_property('title', html, nil, o)
end

function mmrl.og_search_video_url(html, options)
  local o = copy(options)
  local name = o.name or 'video url'
  local secure = o.secure == nil or o.secure
  o.name, o.secure = nil, nil
  local regexes = append_all(og_regexes('video'), og_regexes('video:url'))
  if secure then regexes = append_all(og_regexes('video:secure_url'), regexes) end
  return mmrl.html_search_regex(regexes, html, name, o)
end

function mmrl.og_search_url(html, options)
  return mmrl.og_search_property('url', html, nil, options)
end

function mmrl.html_extract_title(html, options)
  local o = copy(options)
  local name = o.name or 'title'
  o.name = nil
  if o.fatal == nil then o.fatal = false end
  return mmrl.html_search_regex([[(?s)<title\b[^>]*>([^<]+)</title>]], html, name, o)
end

local function meta_regex(prop)
  return [[(?isx)<meta
                    (?=[^>]+(?:itemprop|name|property|id|http-equiv)=(["\']?)]] .. re_escape(prop) .. [[\1)
                    [^>]+?content=(["\'])(?P<content>.*?)\2]]
end

function mmrl.html_search_meta(name, html, display_name, options)
  local names = type(name) == 'table' and name or {name}
  if display_name == nil then display_name = names[1] end
  local o = copy(options)
  if o.fatal == nil then o.fatal = false end
  o.group = 'content'
  local regexes = {}
  for i, n in ipairs(names) do regexes[i] = meta_regex(n) end
  return mmrl.html_search_regex(regexes, html, display_name, o)
end

-- Python's json error for text that does not parse, as yt-dlp's LenientJSONDecoder words it:
-- the message, the place (counted in characters) and the text around it.
local JSON_WS = { [32] = true, [9] = true, [10] = true, [13] = true }
local JSON_ESCAPES = { [34] = true, [92] = true, [47] = true, [98] = true, [102] = true, [110] = true, [114] = true, [116] = true }

local function json_hex4(cps, i)
  for j = i, i + 3 do
    local c = cps[j + 1]
    if not c or not ((c >= 48 and c <= 57) or (c >= 65 and c <= 70) or (c >= 97 and c <= 102)) then return nil end
  end
  return tonumber(utf8.char(cps[i + 1], cps[i + 2], cps[i + 3], cps[i + 4]), 16)
end

local function python_json_error(text)
  local cps = {}
  for _, c in utf8.codes(utf8_replace(text)) do cps[#cps + 1] = c end
  local n = #cps
  if cps[1] == 0xFEFF then return 'Unexpected UTF-8 BOM (decode using utf-8-sig)', 0, cps, true end
  local function at(i) return cps[i + 1] end
  local function skip(i)
    while i < n and JSON_WS[cps[i + 1]] do i = i + 1 end
    return i
  end
  local function fail(msg, pos) error({ msg = msg, pos = pos }, 0) end
  local function stop(pos) error({ stop = pos }, 0) end
  local function word(i, w)
    for j = 1, #w do
      if at(i + j - 1) ~= w:byte(j) then return false end
    end
    return true
  end
  local scan

  local function scan_string(i)
    local begin = i - 1
    while true do
      local c = at(i)
      if c == nil then fail('Unterminated string starting at', begin) end
      if c == 34 then return i + 1 end
      if c == 92 then
        local esc = at(i + 1)
        if esc == nil then fail('Unterminated string starting at', begin) end
        if esc == 117 then
          local uni = json_hex4(cps, i + 2)
          if not uni then fail('Invalid \\uXXXX escape', i + 1) end
          i = i + 6
          if uni >= 0xD800 and uni <= 0xDBFF and at(i) == 92 and at(i + 1) == 117 then
            local low = json_hex4(cps, i + 2)
            if not low then fail('Invalid \\uXXXX escape', i + 1) end
            if low >= 0xDC00 and low <= 0xDFFF then i = i + 6 end
          end
        elseif JSON_ESCAPES[esc] then
          i = i + 2
        else
          fail('Invalid \\escape', i)
        end
      else
        i = i + 1
      end
    end
  end

  local function value_at(i)
    local ok, e = pcall(scan, i)
    if ok then return e end
    if type(e) == 'table' and e.stop then fail('Expecting value', e.stop) end
    error(e, 0)
  end

  local function scan_object(i)
    local c = at(i)
    if c ~= 34 then
      i = skip(i)
      c = at(i)
      if c == 125 then return i + 1 end
      if c ~= 34 then fail('Expecting property name enclosed in double quotes', i) end
    end
    i = i + 1
    while true do
      i = scan_string(i)
      if at(i) ~= 58 then
        i = skip(i)
        if at(i) ~= 58 then fail("Expecting ':' delimiter", i) end
      end
      i = value_at(skip(i + 1))
      i = skip(i)
      c = at(i)
      i = i + 1
      if c == 125 then return i end
      if c ~= 44 then fail("Expecting ',' delimiter", i - 1) end
      local comma = i - 1
      i = skip(i)
      c = at(i)
      i = i + 1
      if c ~= 34 then
        if c == 125 then fail('Illegal trailing comma before end of object', comma) end
        fail('Expecting property name enclosed in double quotes', i - 1)
      end
    end
  end

  local function scan_array(i)
    i = skip(i)
    if at(i) == 93 then return i + 1 end
    while true do
      i = value_at(i)
      i = skip(i)
      local c = at(i)
      i = i + 1
      if c == 93 then return i end
      if c ~= 44 then fail("Expecting ',' delimiter", i - 1) end
      local comma = i - 1
      i = skip(i)
      if at(i) == 93 then fail('Illegal trailing comma before end of array', comma) end
    end
  end

  local function digit(c) return c and c >= 48 and c <= 57 end

  scan = function(i)
    local c = at(i)
    if c == nil then stop(i) end
    if c == 34 then return scan_string(i + 1) end
    if c == 123 then return scan_object(i + 1) end
    if c == 91 then return scan_array(i + 1) end
    if c == 110 and word(i, 'null') then return i + 4 end
    if c == 116 and word(i, 'true') then return i + 4 end
    if c == 102 and word(i, 'false') then return i + 5 end
    if c == 78 and word(i, 'NaN') then return i + 3 end
    if c == 73 and word(i, 'Infinity') then return i + 8 end
    if c == 45 and word(i, '-Infinity') then return i + 9 end
    local j = i
    if at(j) == 45 then j = j + 1 end
    if at(j) == 48 then
      j = j + 1
    elseif digit(at(j)) and at(j) ~= 48 then
      while digit(at(j)) do j = j + 1 end
    else
      stop(i)
    end
    if at(j) == 46 and digit(at(j + 1)) then
      j = j + 2
      while digit(at(j)) do j = j + 1 end
    end
    if at(j) == 101 or at(j) == 69 then
      local k = j + 1
      if at(k) == 43 or at(k) == 45 then k = k + 1 end
      if digit(at(k)) then
        while digit(at(k)) do k = k + 1 end
        j = k
      end
    end
    return j
  end

  local ok, e = pcall(function()
    local i = value_at(skip(0))
    i = skip(i)
    if i ~= n then fail('Extra data', i) end
  end)
  if ok or type(e) ~= 'table' or not e.msg then return nil end
  return e.msg, e.pos, cps, false
end

-- The text of Python's JSONDecodeError for text that does not parse, or nil.
local function json_error_text(text)
  local msg, pos, cps, bare = python_json_error(text)
  if not msg then return nil end
  local line, last = 1, -1
  for i = 0, pos - 1 do
    if cps[i + 1] == 10 then line, last = line + 1, i end
  end
  if not bare then
    local part = {}
    for i = math.max(pos - 10, 0), math.min(pos + 10, #cps) - 1 do part[#part + 1] = utf8.char(cps[i + 1]) end
    msg = msg .. ' in ' .. py_repr(table.concat(part))
  end
  return string.format('%s: line %d column %d (char %d)', msg, line, pos - last, pos)
end

-- _parse_json: the decoded value, or with fatal = false a warning ("errnote: why") and nil.
function mmrl.parse_json(text, video_id, options)
  local o = options or {}
  if o.transform_source then text = o.transform_source(text) end
  local ok, value = pcall(mmrl.json_decode, text, { strict = false, ignore_extra = o.ignore_extra })
  if ok then return value end
  local why = json_error_text(o.ignore_extra and text:gsub('^%s+', '') or text) or tostring(value)
  local errnote = o.errnote
  if errnote == nil then errnote = 'Failed to parse JSON' end
  if o.fatal == nil or o.fatal then
    mmrl.fail(tostring(errnote or '') .. ' (caused by JSONDecodeError(' .. py_repr(why) .. '))', video_id, UNEXPECTED)
  end
  if errnote then mmrl.warn(errnote .. ': ' .. why, video_id) end
  return nil
end

-- _search_json: the JSON value that follows start_pattern, read up to its own end.
function mmrl.search_json(start_pattern, text, name, options)
  local o = options or {}
  local has_default = o.default ~= nil
  local fatal = o.fatal == nil or o.fatal
  if has_default then fatal = false end
  local function default()
    if not has_default then return {} end
    if o.default == null then return nil end
    return o.default
  end
  local pattern = '(?:' .. start_pattern .. [[)\s*(?P<json>]] .. (o.contains_pattern or '{(?s:.+)}') ..
                  [[)\s*(?:]] .. (o.end_pattern or '') .. ')'
  local json_string = mmrl.search_regex(pattern, text, name, {
    group = 'json', fatal = fatal, default = has_default and null or nil, video_id = o.video_id,
  })
  if json_string == nil or json_string == '' then return default() end
  if o.transform_source then json_string = o.transform_source(json_string) end
  local ok, value = pcall(mmrl.json_decode, json_string, {ignore_extra = true, strict = false})
  if ok then return value end
  -- yt-dlp's _parse_json raised an ExtractorError caused by Python's JSONDecodeError; its text is that error's.
  local why = json_error_text((json_string:gsub('^%s+', ''))) or tostring(value)
  local cause = ' (caused by JSONDecodeError(' .. py_repr(why) .. '))'
  if fatal then
    mmrl.fail('Unable to extract ' .. tostring(name) .. ' - Failed to parse JSON' .. cause, o.video_id, UNEXPECTED)
  end
  if not has_default then
    local inner = 'Failed to parse JSON' .. cause .. mmrl.bug_reports_message()
    if o.video_id ~= nil and o.video_id ~= null then inner = tostring(o.video_id) .. ': ' .. inner end
    mmrl.warn('Unable to extract ' .. tostring(name) .. ' - Failed to parse JSON: ' .. inner, o.video_id)
  end
  return default()
end

-- _search_nextjs_data: the JSON a Next.js page keeps in its __NEXT_DATA__ script.
function mmrl.search_nextjs_data(html, video_id, options)
  local o = copy(options)
  o.video_id = video_id
  o.end_pattern = '</script>'
  if o.default ~= nil then o.fatal = false end
  return mmrl.search_json([[<script[^>]+id=['"]__NEXT_DATA__['"][^>]*>]], html, 'next.js data', o)
end

-- mimetype2ext(mt [, default]): mmrl.null as the default stands for Python's None.
local raw_mimetype2ext = mmrl.mimetype2ext
function mmrl.mimetype2ext(mt, default)
  local ext = raw_mimetype2ext(mt, default)
  if ext == null then return nil end
  return ext
end

-- js_to_json: JavaScript object text, as pages carry it, turned into JSON,
-- with the same regular expressions yt-dlp uses. `vars` maps names to the
-- JSON text that stands in for them.
local JS_STRING_RE = [["(?:\\.|[^\\"])*"|'(?:\\.|[^\\'])*'|`(?:\\.|[^\\`])*`]]
local JS_COMMENT_RE = [[/\*(?:(?!\*/).)*?\*/|//[^\r\n\u2028\u2029]*(?:\r\n|[\r\n\u2028\u2029]|$)]]
local JS_SKIP_RE = [[\s*(?:]] .. JS_COMMENT_RE .. [[)?\s*]]
local JS_INTEGER_TABLE = {
  { '(?s)^(0[xX][0-9a-fA-F]+)' .. JS_SKIP_RE .. ':?$', 16 },
  { '(?s)^(0+[0-7]+)' .. JS_SKIP_RE .. ':?$', 8 },
}
local JS_TOKEN_RE = '(?s)' .. JS_STRING_RE .. '|' .. JS_COMMENT_RE .. '|,(?=' .. JS_SKIP_RE .. [[[\]}])|]] ..
    [[void\s0|(?:(?<![0-9])[eE]|[a-df-zA-DF-Z_$])[.a-zA-Z_$0-9]*|]] ..
    [[\b(?:0[xX][0-9a-fA-F]+|(?<!\.)0+[0-7]+)(?:]] .. JS_SKIP_RE .. [[:)?|]] ..
    '[0-9]+(?=' .. JS_SKIP_RE .. ':)|!+'
local js_sub = string.sub
local JS_PASSTHROUGH_ESCAPES = { ['"'] = true, ['\\'] = true, b = true, f = true, n = true, r = true, t = true, u = true }

local function js_number_text(v)
  if math_type(v) == 'integer' then return tostring(v) end
  return py_repr(v)
end

function mmrl.js_to_json(code, vars, options)
  vars = vars or {}
  local strict = options and options.strict or false
  local function process_escape(m)
    local escape = m[1] or m[2]
    if JS_PASSTHROUGH_ESCAPES[escape] then return '\\' .. escape end
    if escape == 'x' then return '\\u00' end
    if escape == '\n' then return '' end
    return escape
  end
  local function template_substitute(m)
    local evaluated = mmrl.js_to_json(m[1], vars, options)
    if js_sub(evaluated, 1, 1) == '"' then
      local ok, value = pcall(mmrl.json_decode, evaluated)
      if ok and type(value) == 'string' then return value end
      if ok then return tostring(value) end
    end
    return evaluated
  end
  local function fix_kv(m)
    local v = m[0]
    if v == 'true' or v == 'false' or v == 'null' then return v end
    if v == 'undefined' or v == 'void 0' then return 'null' end
    local first = js_sub(v, 1, 1)
    if js_sub(v, 1, 2) == '/*' or js_sub(v, 1, 2) == '//' or first == '!' or v == ',' then return '' end
    if first == '"' or first == "'" or first == '`' then
      local body = js_sub(v, 2, -2)
      if first == '`' then body = sub([[(?s)\${([^}]+)}]], template_substitute, body) end
      return '"' .. sub([[(?s)(")|\\(.)]], process_escape, body) .. '"'
    end
    for _, entry in ipairs(JS_INTEGER_TABLE) do
      local im = re_match(entry[1], v)
      if im then
        local digits = im[1]
        if entry[2] == 16 then digits = js_sub(digits, 3) end
        local i = tonumber(digits, entry[2])
        if js_sub(v, -1) == ':' then return '"' .. tostring(i) .. '":' end
        return tostring(i)
      end
    end
    local value = vars[v]
    if value ~= nil then
      if not strict and not pcall(mmrl.json_decode, value) then return mmrl.json_encode(value) end
      return value
    end
    if not strict then return '"' .. v .. '"' end
    error('Unknown value: ' .. v, 0)
  end
  local function create_map(m)
    local pairs_list = mmrl.json_decode(mmrl.js_to_json(m[1] or '[]', vars))
    local parts, seen, order = {}, {}, {}
    for _, pair in ipairs(pairs_list) do
      local key = pair[1]
      if type(key) == 'string' then key = mmrl.json_encode(key)
      elseif key == null then key = '"null"'
      elseif type(key) == 'boolean' then key = key and '"true"' or '"false"'
      else key = '"' .. js_number_text(key) .. '"' end
      if not seen[key] then order[#order + 1] = key end
      seen[key] = mmrl.json_encode(pair[2])
    end
    for _, key in ipairs(order) do parts[#parts + 1] = key .. ': ' .. seen[key] end
    return '{' .. concat(parts, ', ') .. '}'
  end
  code = sub([[(?:new\s+)?Array\((.*?)\)]], '[\\g<1>]', code)
  code = sub([[new Map\((\[.*?\])?\)]], create_map, code)
  if not strict then
    code = sub([[new Date\((]] .. JS_STRING_RE .. [[)\)]], [[\g<1>]], code)
    code = sub([[new \w+\((.*?)\)]], function(m) return mmrl.json_encode(m[0]) end, code)
    code = sub([[parseInt\([^\d]+(\d+)[^\d]+\)]], [[\1]], code)
    code = sub([[\(function\([^)]*\)\s*\{[^}]*\}\s*\)\s*\(\s*(["'][^)]*["'])\s*\)]], [[\1]], code)
  end
  return sub(JS_TOKEN_RE, fix_kv, code)
end

-- HTML elements, as yt-dlp's get_element_* helpers and extract_attributes
-- find them. They drive Python's html.parser, so this is a tokenizer that
-- reads markup the way that parser does, fed in the same pieces: what it
-- leaves for later and where it gives up decide what yt-dlp returns.

local find, ssub, utf8_len, utf8_offset = string.find, string.sub, utf8.len, utf8.offset

local SPACE = "\t\n\r\f "
local TAG_NAME = "[a-zA-Z][^\t\n\r\f />]*"
local ATTR_NAME = "(?<=['\"\t\n\r\f /])[^\t\n\r\f />][^\t\n\r\f /=>]*"
local ATTR_VALUE = "(?:'[^']*'|\"[^\"]*\"|(?!['\"])[^>\t\n\r\f ]*)"
local VALUE_PART = "[" .. SPACE .. "]*=[" .. SPACE .. "]*"
-- Where a tag ends: its name, then attributes, then ">" if it has come.
local TAG_END = TAG_NAME .. "[" .. SPACE .. "/]*(?:" .. ATTR_NAME .. "(?:" .. VALUE_PART .. ATTR_VALUE ..
    ")?[" .. SPACE .. "/]*)*>?"
local TAG_START = "(" .. TAG_NAME .. ")(?:[" .. SPACE .. "]|/(?!>))*"
local ATTRIBUTE = "(" .. ATTR_NAME .. ")(" .. VALUE_PART .. "(" .. ATTR_VALUE .. "))?(?:[" .. SPACE .. "]|/(?!>))*"
-- Elements whose content is text up to their own end tag.
local TEXT_ELEMENTS = {
  script = true, style = true, xmp = true, iframe = true, noembed = true, noframes = true, plaintext = true,
  textarea = true, title = true,
}

local function length(s)
  return utf8_len(s) or #s
end

-- The last "&" in the final 34 characters from position i on, if a reference may be cut there.
local function cut_reference(buf, i, n)
  local from = i
  local chars = utf8_len(buf, i)
  if chars and chars > 34 then from = utf8_offset(buf, -34, n + 1) end
  local amp
  local at = find(buf, "&", from, true)
  while at do
    amp = at
    at = find(buf, "&", at + 1, true)
  end
  return amp and not find(buf, "[\t\n\r\f ;]", amp)
end

-- The end of the markup at i ("<" followed by something), or nil when it has not all come.
-- Start and end tags are passed to the parser's handlers; the first true they return stops it.
local function markup(p, buf, i, n, at_end)
  local c = ssub(buf, i + 1, i + 1)
  if find(c, "^[a-zA-Z]") then
    local _, _, e = re_match(TAG_END, buf, nil, i + 1)
    if ssub(buf, e, e) ~= ">" then return nil end
    local m, _, k = re_match(TAG_START, buf, nil, i + 1)
    local tag = py_lower(m[1])
    local attrs = {}
    k = k + 1
    while k <= e do
      local a, _, ae = re_match(ATTRIBUTE, buf, nil, k)
      if not a then break end
      local value = a[3]
      if not a[2] then
        value = null
      else
        local q = ssub(value, 1, 1)
        if (q == "'" or q == '"') and ssub(value, -1) == q then value = ssub(value, 2, -2) end
        if value ~= "" then value = unescape_attr(value) end
      end
      attrs[#attrs + 1] = { py_lower(a[1]), value }
      k = ae + 1
    end
    local close = re_fullmatch([[\s*(/?>)\s*]], ssub(buf, k, e))
    if not close then return e + 1 end -- read as text
    if close[1] == "/>" then
      if p.on_start and p.on_start(tag, attrs) then return e + 1, true end
      if p.on_end and p.on_end(tag) then return e + 1, true end
    else
      if p.on_start and p.on_start(tag, attrs) then return e + 1, true end
      if TEXT_ELEMENTS[tag] then p.text_element = tag end
    end
    return e + 1
  elseif c == "/" then
    if not find(buf, ">", i + 2, true) then return nil end
    if not find(ssub(buf, i + 2, i + 2), "^[a-zA-Z]") then
      if ssub(buf, i + 2, i + 2) == ">" then return i + 3 end
      return find(buf, ">", i + 2, true) + 1 -- a bogus comment
    end
    local _, _, e = re_match(TAG_END, buf, nil, i + 2)
    if ssub(buf, e, e) ~= ">" then return nil end
    local tag = py_lower(re_match(TAG_START, buf, nil, i + 2)[1])
    local stop = p.on_end and p.on_end(tag)
    p.text_element = nil
    return e + 1, stop
  elseif ssub(buf, i, i + 3) == "<!--" then
    local after = ssub(buf, i + 4, i + 5)
    if ssub(after, 1, 1) == ">" then return i + 5 end
    if after == "->" then return i + 6 end
    local _, e = find(buf, "%-%-!?>", i + 4)
    return e and e + 1
  elseif c == "?" then
    local e = find(buf, ">", i + 2, true)
    return e and e + 1
  elseif c == "!" then
    if ssub(buf, i, i + 8) == "<![CDATA[" then
      local e = find(buf, "]]>", i + 9, true)
      return e and e + 3
    end
    local e = find(buf, ">", ssub(buf, i, i + 8):lower() == "<!doctype" and i + 9 or i + 2, true)
    return e and e + 1
  elseif i < n or at_end then
    return i + 1 -- a "<" that starts nothing
  end
  return nil
end

-- html.parser's goahead: reads what it can of the buffer. Returns true when a handler stopped it.
local function goahead(p, at_end)
  local buf = p.buf
  local i, n = 1, #buf
  while i <= n do
    local j
    local elem = p.text_element
    if not elem then
      j = find(buf, "<", i, true)
      if not j then
        if not at_end and cut_reference(buf, i, n) then break end
        j = n + 1
      end
    elseif elem == "plaintext" then
      j = n + 1
    else
      local _, s = re_search("</" .. elem .. "(?=[\t\n\r\f />])", buf, "ia", i)
      if not s then break end
      j = s
    end
    i = j
    if i > n then break end
    local k, stop = markup(p, buf, i, n, at_end)
    if stop then return true end
    if not k then
      if not at_end then break end
      k = n + 1
    end
    i = k
  end
  if at_end then i = n + 1 end
  p.buf = ssub(buf, i)
  return false
end

local function new_parser(on_start, on_end)
  return { buf = "", pending = {}, pending_len = 0, threshold = 1, on_start = on_start, on_end = on_end }
end

-- HTMLParser.feed: text waits until enough has piled up, as Python's does.
local function feed(p, data)
  p.pending_len = p.pending_len + length(data)
  if p.pending_len < p.threshold then
    p.pending[#p.pending + 1] = data
    return false
  end
  p.pending[#p.pending + 1] = data
  p.buf = p.buf .. concat(p.pending)
  p.pending, p.pending_len = {}, 0
  local n = length(p.buf)
  if goahead(p, false) then return true end
  p.threshold = length(p.buf) < n and 1 or n
  return false
end

local function close(p)
  p.buf = p.buf .. concat(p.pending)
  p.pending, p.pending_len = {}, 0
  return goahead(p, true)
end

function mmrl.extract_attributes(html)
  local attrs = {}
  local p = new_parser(function(_, list)
    for _, a in ipairs(list) do attrs[a[1]] = a[2] end
    return true
  end)
  if not feed(p, html) then close(p) end
  return attrs
end

local function parse_error(text)
  error(text, 0)
end

function mmrl.get_element_text_and_html_by_tag(tag, html)
  local whole_start = find(html, "<" .. tag, 1, true)
  if not whole_start then parse_error("opening " .. tag .. " tag not found") end
  local gt = find(html, ">", whole_start, true)
  if not gt then parse_error("malformed opening " .. tag .. " tag") end
  local content_start = gt + 1
  local stack = {}
  local p = new_parser(function(name)
    stack[#stack + 1] = name
  end, function(name)
    if #stack == 0 then parse_error("no tags in the stack") end
    while #stack > 0 do
      local inner = table.remove(stack)
      if inner == name then return #stack == 0 end
    end
    parse_error("matching opening tag for closing " .. name .. " tag not found")
  end)
  if feed(p, ssub(html, whole_start, gt)) then
    -- Python's parser escapes here with its own exception, which has no text.
    parse_error("the element closed in its opening tag")
  end
  if stack[1] ~= tag then parse_error("parser did not match opening " .. tag .. " tag") end
  local closing = "</" .. tag .. ">"
  local offset = content_start
  while offset <= #html do
    local cs, ce = find(html, closing, offset, true)
    if not cs then parse_error("closing " .. tag .. " tag not found") end
    if feed(p, ssub(html, offset, ce)) then
      return ssub(html, content_start, cs - 1), ssub(html, whole_start, ce)
    end
    offset = ce + 1
  end
  parse_error("unexpected end of html")
end

local ANY_TAG = [[[\w:.-]+]]

function mmrl.get_elements_text_and_html_by_attribute(attribute, value, html, options)
  local out = {}
  if value == nil or value == "" then return out end
  local o = options or {}
  local quote = re_match([=[[\s"'`=<>]]=], value) and "" or "?"
  if o.escape_value ~= false then value = re_escape(value) end
  local pattern = "(?x)\n<(?P<tag>" .. (o.tag or ANY_TAG) .. ")\n" ..
      [[(?:\s(?:[^>"']|"[^"]*"|'[^']*')*)?]] .. "\n" ..
      [[\s]] .. re_escape(attribute) .. [=[\s*=\s*(?P<_q>['"]]=] .. quote .. ")(?-x:" .. value .. ")(?P=_q)\n"
  for m, s in mmrl.re_gmatch(pattern, html) do
    local content, whole = mmrl.get_element_text_and_html_by_tag(m.tag, ssub(html, s))
    content = sub([[^(?P<q>["'])(?P<content>.*)(?P=q)$]], [[\g<content>]], content, "s")
    out[#out + 1] = { mmrl.html_unescape(content), whole }
  end
  return out
end

local function texts(list, index)
  local out = {}
  for i, pair in ipairs(list) do out[i] = pair[index] end
  return out
end

local function class_value(class_name)
  return [=[[^'"]*(?<=['"\s])]=] .. re_escape(class_name) .. [=[(?=['"\s])[^'"]*]=]
end

function mmrl.get_elements_by_attribute(attribute, value, html, options)
  return texts(mmrl.get_elements_text_and_html_by_attribute(attribute, value, html, options), 1)
end

function mmrl.get_elements_html_by_attribute(attribute, value, html, options)
  return texts(mmrl.get_elements_text_and_html_by_attribute(attribute, value, html, options), 2)
end

function mmrl.get_elements_by_class(class_name, html)
  return mmrl.get_elements_by_attribute("class", class_value(class_name), html, { escape_value = false })
end

function mmrl.get_elements_html_by_class(class_name, html)
  return mmrl.get_elements_html_by_attribute("class", class_value(class_name), html, { escape_value = false })
end

function mmrl.get_element_by_attribute(attribute, value, html, options)
  return mmrl.get_elements_by_attribute(attribute, value, html, options)[1]
end

function mmrl.get_element_html_by_attribute(attribute, value, html, options)
  return mmrl.get_elements_html_by_attribute(attribute, value, html, options)[1]
end

function mmrl.get_element_by_class(class_name, html)
  return mmrl.get_elements_by_class(class_name, html)[1]
end

function mmrl.get_element_html_by_class(class_name, html)
  return mmrl.get_elements_html_by_class(class_name, html)[1]
end

function mmrl.get_element_by_id(id, html, options)
  return mmrl.get_element_by_attribute("id", id, html, options)
end

function mmrl.get_element_html_by_id(id, html, options)
  return mmrl.get_element_html_by_attribute("id", id, html, options)
end

-- URLs, as Python's urllib.parse handles them (mmrl.urllib), and yt-dlp's
-- URL helpers built on it. A table that stands for a Python dict of query
-- values is either a list of {name, value} pairs, which keeps their order,
-- or a table keyed by name, read in order of name.

local gsub, lower, char, byte, format = string.gsub, string.lower, string.char, string.byte, string.format
local sort = table.sort

local function set(list)
  local t = {}
  for _, v in ipairs(list) do t[v] = true end
  return t
end

local USES_RELATIVE = set { "", "ftp", "http", "gopher", "nntp", "imap", "wais", "file", "https", "shttp", "mms",
  "prospero", "rtsp", "rtsps", "rtspu", "sftp", "svn", "svn+ssh", "ws", "wss" }
local USES_NETLOC = set { "", "ftp", "http", "gopher", "nntp", "telnet", "imap", "wais", "file", "mms", "https",
  "shttp", "snews", "prospero", "rtsp", "rtsps", "rtspu", "rsync", "svn", "svn+ssh", "sftp", "nfs", "git", "git+ssh",
  "ws", "wss", "itms-services" }
local USES_PARAMS = set { "", "ftp", "hdl", "prospero", "http", "imap", "https", "shttp", "rtsp", "rtsps", "rtspu",
  "sip", "sips", "mms", "sftp", "tel" }

local function value_error(text)
  error(text, 0)
end

-- str.split(sep, maxsplit) for a plain separator.
local function split(s, sep, maxsplit)
  local out, from = {}, 1
  while true do
    if maxsplit and #out >= maxsplit then break end
    local i, j = find(s, sep, from, true)
    if not i then break end
    out[#out + 1] = ssub(s, from, i - 1)
    from = j + 1
  end
  out[#out + 1] = ssub(s, from)
  return out
end

-- str.partition(sep): before, true or false, after.
local function partition(s, sep, last)
  local i, j
  if last then
    local at = find(s, sep, 1, true)
    while at do
      i, j = at, at + #sep - 1
      at = find(s, sep, at + 1, true)
    end
  else
    i, j = find(s, sep, 1, true)
  end
  if not i then
    if last then return "", false, s end
    return s, false, ""
  end
  return ssub(s, 1, i - 1), true, ssub(s, j + 1)
end

local function last_index(s, c)
  local at, found = find(s, c, 1, true), nil
  while at do
    found = at
    at = find(s, c, at + 1, true)
  end
  return found
end

-- ipaddress.IPv4Address accepts it.
local function is_ipv4(s)
  if s == "" or find(s, "/", 1, true) then return false end
  local octets = split(s, ".")
  if #octets ~= 4 then return false end
  for _, o in ipairs(octets) do
    if o == "" or find(o, "[^0-9]") or #o > 3 then return false end
    if o ~= "0" and ssub(o, 1, 1) == "0" then return false end
    if tonumber(o) > 255 then return false end
  end
  return true
end

-- ipaddress.IPv6Address accepts it.
local function is_ipv6(s)
  if find(s, "/", 1, true) then return false end
  local addr, has_scope, scope = partition(s, "%")
  if has_scope and (scope == "" or find(scope, "%", 1, true)) then return false end
  if addr == "" or length(addr) > 45 then return false end
  local parts = split(addr, ":", 9)
  if #parts < 3 then return false end
  if find(parts[#parts], ".", 1, true) then
    if not is_ipv4(table.remove(parts)) then return false end
    parts[#parts + 1] = "0"
    parts[#parts + 1] = "0"
  end
  if #parts > 9 then return false end
  local skip
  for i = 2, #parts - 1 do
    if parts[i] == "" then
      if skip then return false end
      skip = i
    end
  end
  local hi, lo
  if skip then
    hi, lo = skip - 1, #parts - skip
    if parts[1] == "" then
      hi = hi - 1
      if hi ~= 0 then return false end
    end
    if parts[#parts] == "" then
      lo = lo - 1
      if lo ~= 0 then return false end
    end
    if 8 - (hi + lo) < 1 then return false end
  else
    if #parts ~= 8 or parts[1] == "" or parts[#parts] == "" then return false end
    hi, lo = #parts, 0
  end
  local function hextet(h)
    return h ~= "" and not find(h, "[^0-9a-fA-F]") and #h <= 4
  end
  for i = 1, hi do
    if not hextet(parts[i]) then return false end
  end
  for i = #parts - lo + 1, #parts do
    if not hextet(parts[i]) then return false end
  end
  return true
end

local function check_bracketed_host(host)
  if find(host, "^[vV]") then
    if not re_match([[\A[vV][a-fA-F0-9]+\..+\Z]], host) then value_error("IPvFuture address is invalid") end
  elseif is_ipv4(host) then
    value_error("An IPv4 address cannot be in brackets")
  elseif not is_ipv6(host) then
    value_error(py_repr(host) .. " does not appear to be an IPv4 or IPv6 address")
  end
end

local function check_bracketed_netloc(netloc)
  local _, _, host_and_port = partition(netloc, "@", true)
  local before, open, bracketed = partition(host_and_port, "[")
  local host
  if open then
    if before ~= "" then value_error("Invalid IPv6 URL") end
    local port
    host, _, port = partition(bracketed, "]")
    if port ~= "" and ssub(port, 1, 1) ~= ":" then value_error("Invalid IPv6 URL") end
  else
    host = partition(host_and_port, ":")
  end
  check_bracketed_host(host)
end

local function urlsplit(url, scheme, allow_fragments)
  scheme = scheme or ""
  if allow_fragments == nil then allow_fragments = true end
  url = gsub(url, "^[\0- ]+", "")
  scheme = gsub(gsub(scheme, "^[\0- ]+", ""), "[\0- ]+$", "")
  url = gsub(url, "[\t\r\n]", "")
  scheme = gsub(scheme, "[\t\r\n]", "")
  local netloc, query, fragment = "", "", ""
  local i = find(url, ":", 1, true)
  if i and i > 1 and find(url, "^[a-zA-Z]") and not find(ssub(url, 1, i - 1), "[^a-zA-Z0-9+.%-]") then
    scheme, url = lower(ssub(url, 1, i - 1)), ssub(url, i + 1)
  end
  if ssub(url, 1, 2) == "//" then
    local delim = #url + 1
    for _, c in ipairs { "/", "?", "#" } do
      local w = find(url, c, 3, true)
      if w and w < delim then delim = w end
    end
    netloc, url = ssub(url, 3, delim - 1), ssub(url, delim)
    local open, close = find(netloc, "[", 1, true), find(netloc, "]", 1, true)
    if (open and not close) or (close and not open) then value_error("Invalid IPv6 URL") end
    if open and close then check_bracketed_netloc(netloc) end
  end
  if allow_fragments and find(url, "#", 1, true) then
    local _
    url, _, fragment = partition(url, "#")
  end
  if find(url, "?", 1, true) then
    local _
    url, _, query = partition(url, "?")
  end
  return { scheme = scheme, netloc = netloc, path = url, query = query, fragment = fragment }
end

local function urlparse(url, scheme, allow_fragments)
  local r = urlsplit(url, scheme, allow_fragments)
  r.params = ""
  local path = r.path
  if USES_PARAMS[r.scheme] and find(path, ";", 1, true) then
    local i
    local slash = last_index(path, "/")
    if slash then
      i = find(path, ";", slash, true)
    else
      i = find(path, ";", 1, true)
    end
    if i then r.path, r.params = ssub(path, 1, i - 1), ssub(path, i + 1) end
  end
  return r
end

local function urlunsplit(t)
  local scheme, netloc, url = t.scheme or "", t.netloc or "", t.path or ""
  local query, fragment = t.query or "", t.fragment or ""
  if netloc ~= "" then
    if url ~= "" and ssub(url, 1, 1) ~= "/" then url = "/" .. url end
    url = "//" .. netloc .. url
  elseif ssub(url, 1, 2) == "//" then
    url = "//" .. url
  elseif scheme ~= "" and USES_NETLOC[scheme] and (url == "" or ssub(url, 1, 1) == "/") then
    url = "//" .. url
  end
  if scheme ~= "" then url = scheme .. ":" .. url end
  if query ~= "" then url = url .. "?" .. query end
  if fragment ~= "" then url = url .. "#" .. fragment end
  return url
end

local function urlunparse(t)
  local path = t.path or ""
  if t.params and t.params ~= "" then path = path .. ";" .. t.params end
  return urlunsplit { scheme = t.scheme, netloc = t.netloc, path = path, query = t.query, fragment = t.fragment }
end

local function py_urljoin(base, url, allow_fragments)
  if base == nil or base == "" then return url end
  if url == nil or url == "" then return base end
  if allow_fragments == nil then allow_fragments = true end
  local b = urlparse(base, "", allow_fragments)
  local u = urlparse(url, b.scheme, allow_fragments)
  local scheme, netloc, path, params, query, fragment = u.scheme, u.netloc, u.path, u.params, u.query, u.fragment
  if scheme ~= b.scheme or not USES_RELATIVE[scheme] then return url end
  if USES_NETLOC[scheme] then
    if netloc ~= "" then
      return urlunparse { scheme = scheme, netloc = netloc, path = path, params = params, query = query,
                          fragment = fragment }
    end
    netloc = b.netloc
  end
  if path == "" and params == "" then
    path, params = b.path, b.params
    if query == "" then query = b.query end
    return urlunparse { scheme = scheme, netloc = netloc, path = path, params = params, query = query,
                        fragment = fragment }
  end
  local base_parts = split(b.path, "/")
  if base_parts[#base_parts] ~= "" then table.remove(base_parts) end
  local segments
  if ssub(path, 1, 1) == "/" then
    segments = split(path, "/")
  else
    segments = base_parts
    for _, seg in ipairs(split(path, "/")) do segments[#segments + 1] = seg end
    if #segments >= 2 then
      local kept = { segments[1] }
      for k = 2, #segments - 1 do
        if segments[k] ~= "" then kept[#kept + 1] = segments[k] end
      end
      kept[#kept + 1] = segments[#segments]
      segments = kept
    end
  end
  local resolved = {}
  for _, seg in ipairs(segments) do
    if seg == ".." then
      if #resolved > 0 then table.remove(resolved) end
    elseif seg ~= "." then
      resolved[#resolved + 1] = seg
    end
  end
  local tail = segments[#segments]
  if tail == "." or tail == ".." then resolved[#resolved + 1] = "" end
  local joined = concat(resolved, "/")
  if joined == "" then joined = "/" end
  return urlunparse { scheme = scheme, netloc = netloc, path = joined, params = params, query = query,
                      fragment = fragment }
end

local ALWAYS_SAFE = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-~"

local function quote(s, safe)
  if s == "" then return s end
  if safe == nil then safe = "/" end
  local keep = {}
  for k = 1, #ALWAYS_SAFE do keep[byte(ALWAYS_SAFE, k)] = true end
  for k = 1, #safe do
    local b = byte(safe, k)
    if b < 128 then keep[b] = true end
  end
  return (gsub(s, ".", function(c)
    if keep[byte(c)] then return c end
    return format("%%%02X", byte(c))
  end))
end

local function quote_plus(s, safe)
  safe = safe or ""
  if not find(s, " ", 1, true) then return quote(s, safe) end
  return (gsub(quote(s, safe .. " "), " ", "+"))
end

local function unquote(s)
  if not find(s, "%", 1, true) then return s end
  return (gsub(s, "[\0-\127]+", function(run)
    return utf8_replace((gsub(run, "%%(%x%x)", function(h) return char(tonumber(h, 16)) end)))
  end))
end

local function unquote_plus(s)
  return unquote((gsub(s, "%+", " ")))
end

local function parse_qsl(qs, options)
  local o = options or {}
  local separator = o.separator
  if separator == nil then separator = "&" end
  if type(separator) ~= "string" or separator == "" then
    value_error("Separator must be of type string or bytes.")
  end
  local out = {}
  if qs == nil or qs == "" then return out end
  local fields = split(qs, separator)
  if o.max_num_fields and o.max_num_fields < #fields then value_error("Max number of fields exceeded") end
  for _, nv in ipairs(fields) do
    if nv ~= "" or o.strict_parsing then
      local name, has_eq, value = partition(nv, "=")
      if not has_eq and o.strict_parsing then value_error("bad query field: " .. py_repr(nv)) end
      if value ~= "" or o.keep_blank_values then
        out[#out + 1] = { unquote_plus(name), unquote_plus(value) }
      end
    end
  end
  return out
end

-- parse_qs as a list of {name, values} in the order the names first come.
local function ordered_qs(qs, options)
  local out, at = {}, {}
  for _, pair in ipairs(parse_qsl(qs, options)) do
    local k = at[pair[1]]
    if k then
      local values = out[k][2]
      values[#values + 1] = pair[2]
    else
      out[#out + 1] = { pair[1], { pair[2] } }
      at[pair[1]] = #out
    end
  end
  return out
end

local function parse_qs(qs, options)
  local out = {}
  for _, pair in ipairs(ordered_qs(qs, options)) do out[pair[1]] = pair[2] end
  return out
end

-- A dict of query values as a list of {name, value} pairs.
local function query_pairs(query)
  if query[1] ~= nil or next(query) == nil then return query end
  local names = {}
  for k in pairs(query) do names[#names + 1] = k end
  sort(names, function(a, b) return py_str(a) < py_str(b) end)
  local out = {}
  for i, k in ipairs(names) do out[i] = { k, query[k] } end
  return out
end

local function urlencode(query, doseq, safe)
  safe = safe or ""
  local out = {}
  for _, pair in ipairs(query_pairs(query)) do
    local k, v = quote_plus(py_str(pair[1]), safe), pair[2]
    if doseq and type(v) == "table" and v ~= null then
      for _, elt in ipairs(v) do out[#out + 1] = k .. "=" .. quote_plus(py_str(elt), safe) end
    else
      out[#out + 1] = k .. "=" .. quote_plus(py_str(v), safe)
    end
  end
  return concat(out, "&")
end

mmrl.urllib = {
  urlsplit = urlsplit,
  urlparse = urlparse,
  urlunsplit = urlunsplit,
  urlunparse = urlunparse,
  urljoin = py_urljoin,
  quote = quote,
  quote_plus = quote_plus,
  unquote = unquote,
  unquote_plus = unquote_plus,
  parse_qsl = parse_qsl,
  parse_qs = parse_qs,
  urlencode = urlencode,
}

function mmrl.urljoin(base, path)
  if type(path) ~= "string" or path == "" then return nil end
  if re_match([[(?:[a-zA-Z][a-zA-Z0-9+-.]*:)?//]], path) then return path end
  if type(base) ~= "string" or not re_match([[^(?:https?:)?//]], base) then return nil end
  return py_urljoin(base, path)
end

function mmrl.parse_qs(url, options)
  return parse_qs(urlparse(url).query, options)
end

local COMPONENTS = { "scheme", "netloc", "path", "params", "query", "fragment" }

function mmrl.update_url(url, options)
  local o = options or {}
  local update = o.query_update
  if update and next(update) == nil then update = nil end
  local changes = false
  for _, c in ipairs(COMPONENTS) do
    if o[c] ~= nil then changes = true end
  end
  if not changes and not update then return url end
  local parts = urlparse(url)
  for _, c in ipairs(COMPONENTS) do
    if o[c] ~= nil then parts[c] = o[c] end
  end
  if update then
    local merged, at = ordered_qs(parts.query), {}
    for i, pair in ipairs(merged) do at[pair[1]] = i end
    for _, pair in ipairs(query_pairs(update)) do
      local name = py_str(pair[1])
      if at[name] then
        merged[at[name]] = { name, pair[2] }
      else
        merged[#merged + 1] = { name, pair[2] }
        at[name] = #merged
      end
    end
    parts.query = urlencode(merged, true, o.safe)
  end
  return urlunparse(parts)
end

function mmrl.update_url_query(url, query, options)
  return mmrl.update_url(url, { query_update = query, safe = options and options.safe })
end

function mmrl.url_basename(url)
  local path = gsub(gsub(urlparse(url).path, "^/+", ""), "/+$", "")
  local parts = split(path, "/")
  return parts[#parts]
end

function mmrl.base_url(url)
  local _, _, e = re_match([[https?://[^?#]+/]], url)
  return e and ssub(url, 1, e) or nil
end

function mmrl.sanitize_url(url, options)
  if url == nil or url == null then return nil end
  local scheme = options and options.scheme or "http"
  if ssub(url, 1, 2) == "//" then return scheme .. ":" .. url end
  if re_match([[^httpss://]], url) then return sub([[^httpss://]], "https://", url) end
  if re_match([[^rmtp([es]?)://]], url) then return sub([[^rmtp([es]?)://]], [[rtmp\1://]], url) end
  return url
end

-- _proto_relative_url: scheme ends with ":", and is "https:" unless given.
function mmrl.proto_relative_url(url, scheme)
  scheme = scheme or "https:"
  return mmrl.sanitize_url(url, { scheme = ssub(scheme, 1, -2) })
end

function mmrl.str_or_none(v, default)
  if v == nil or v == null then return default end
  return py_str(v)
end

local function truthy(v)
  if v == nil or v == null or v == false or v == "" or v == 0 then return false end
  if type(v) == "table" then return next(v) ~= nil end
  return true
end

local function list_values(list)
  local keys = {}
  for k in pairs(list) do
    if math_type(k) == "integer" and k >= 1 then keys[#keys + 1] = k end
  end
  sort(keys)
  local out = {}
  for i, k in ipairs(keys) do out[i] = list[k] end
  return out
end

-- join_nonempty(*values, delim=...): values is a list, which may have holes where a value is nil.
-- yt-dlp's bug_reports_message(before): the ask to report a bug, after `before` (";" if not given).
function mmrl.bug_reports_message(before)
    local msg = mmrl.report_text
    before = (before == nil and ";" or tostring(before)):gsub("%s+$", "")
    if before == "" or before:find("[%.!%?]$") then
        msg = msg:sub(1, 1):upper() .. msg:sub(2)
    end
    return (before ~= "" and before .. " " or "") .. msg
end

function mmrl.join_nonempty(values, options)
  local delim = options and options.delim or "-"
  local out = {}
  for _, v in ipairs(list_values(values)) do
    if truthy(v) then out[#out + 1] = py_str(v) end
  end
  return concat(out, delim)
end

-- The value at path in obj: a key, or a list of keys to follow.
local function at_path(obj, path)
  local val = obj
  for _, key in ipairs(type(path) == "table" and path or { path }) do
    if type(val) ~= "table" or val == null then return nil end
    val = val[key]
  end
  if val == null then return nil end
  return val
end

-- format_field(obj, field, template, ignore=..., default=..., func=...): field is a key, a list of keys, or a
-- list of such paths, tried in turn as traverse_obj tries them.
function mmrl.format_field(obj, field, template, options)
  local o = options or {}
  local val = obj
  if field ~= nil then
    val = nil
    for _, path in ipairs(type(field) == "table" and field or { field }) do
      val = at_path(obj, path)
      if val ~= nil then break end
    end
  end
  local skip
  if o.ignore == nil then
    skip = not truthy(val)
  else
    local ignore = type(o.ignore) == "table" and o.ignore ~= null and o.ignore or { o.ignore }
    for _, x in ipairs(ignore) do
      if x == val or (x == null and val == nil) then skip = true end
    end
  end
  if skip then
    if o.default == nil then return "" end
    if o.default == null then return nil end
    return o.default
  end
  if o.func then val = o.func(val) end
  local text = py_str(val)
  return (gsub(template or "%s", "%%([%%sd])", function(c)
    if c == "%" then return "%" end
    return text
  end))
end

-- yt-dlp's truncate_string: s cut to `left` characters with "..." at the cut, and the last `right` kept.
function mmrl.truncate_string(s, left, right)
  right = right or 0
  if s == nil or s == null then return s end
  if type(s) ~= "string" then error("mmrl.truncate_string: s must be text", 2) end
  if math.type(left) ~= "integer" or left <= 3 or math.type(right) ~= "integer" or right < 0 then
    error("mmrl.truncate_string: left must be a whole number above 3 and right one of 0 or more", 2)
  end
  local n = utf8.len(s)
  if not n then error("mmrl.truncate_string: s is not UTF-8", 2) end
  if n <= left + right then return s end
  local head = s:sub(1, utf8.offset(s, left - 2) - 1)
  local tail = right > 0 and s:sub(utf8.offset(s, n - right + 1)) or ""
  return head .. "..." .. tail
end

-- yt-dlp's _yes_playlist: for a URL that names both a playlist and a video in it, whether to
-- give the playlist (true) or just the video (false), saying which as yt-dlp does. Either id
-- may be true to name no id in the message; with only one of them, the answer needs no message.
function mmrl.yes_playlist(playlist_id, video_id, options)
  if not playlist_id or not video_id then return not video_id end
  options = options or {}
  local playlist_label = options.playlist_label or "playlist"
  local video_label = options.video_label or "video"
  local v = video_id == true and "" or (" " .. tostring(video_id))
  local p = playlist_id == true and "" or (" " .. tostring(playlist_id))
  if mmrl.no_playlist() then
    mmrl.report("Downloading just the " .. video_label .. v .. " because of --no-playlist")
    return false
  end
  mmrl.report("Downloading " .. playlist_label .. p .. " - add --no-playlist to download just the " .. video_label .. v)
  return true
end

-- yt-dlp's age_restricted(content_limit, age_limit): whether content for `content_limit` and up
-- should be kept from the viewer, by the age the host set (none: nothing is kept back).
function mmrl.age_restricted(content_limit)
  local age = mmrl.age_limit()
  if age == nil or content_limit == nil then return false end
  return age < content_limit
end

-- yt-dlp's ISO3166Utils: country names by their two-letter codes.
local COUNTRIES = {
  AF = "Afghanistan", AX = "Åland Islands", AL = "Albania", DZ = "Algeria", AS = "American Samoa",
  AD = "Andorra", AO = "Angola", AI = "Anguilla", AQ = "Antarctica", AG = "Antigua and Barbuda",
  AR = "Argentina", AM = "Armenia", AW = "Aruba", AU = "Australia", AT = "Austria", AZ = "Azerbaijan",
  BS = "Bahamas", BH = "Bahrain", BD = "Bangladesh", BB = "Barbados", BY = "Belarus", BE = "Belgium",
  BZ = "Belize", BJ = "Benin", BM = "Bermuda", BT = "Bhutan", BO = "Bolivia, Plurinational State of",
  BQ = "Bonaire, Sint Eustatius and Saba", BA = "Bosnia and Herzegovina", BW = "Botswana",
  BV = "Bouvet Island", BR = "Brazil", IO = "British Indian Ocean Territory", BN = "Brunei Darussalam",
  BG = "Bulgaria", BF = "Burkina Faso", BI = "Burundi", KH = "Cambodia", CM = "Cameroon", CA = "Canada",
  CV = "Cape Verde", KY = "Cayman Islands", CF = "Central African Republic", TD = "Chad", CL = "Chile",
  CN = "China", CX = "Christmas Island", CC = "Cocos (Keeling) Islands", CO = "Colombia", KM = "Comoros",
  CG = "Congo", CD = "Congo, the Democratic Republic of the", CK = "Cook Islands", CR = "Costa Rica",
  CI = "Côte d'Ivoire", HR = "Croatia", CU = "Cuba", CW = "Curaçao", CY = "Cyprus", CZ = "Czech Republic",
  DK = "Denmark", DJ = "Djibouti", DM = "Dominica", DO = "Dominican Republic", EC = "Ecuador", EG = "Egypt",
  SV = "El Salvador", GQ = "Equatorial Guinea", ER = "Eritrea", EE = "Estonia", ET = "Ethiopia",
  FK = "Falkland Islands (Malvinas)", FO = "Faroe Islands", FJ = "Fiji", FI = "Finland", FR = "France",
  GF = "French Guiana", PF = "French Polynesia", TF = "French Southern Territories", GA = "Gabon",
  GM = "Gambia", GE = "Georgia", DE = "Germany", GH = "Ghana", GI = "Gibraltar", GR = "Greece",
  GL = "Greenland", GD = "Grenada", GP = "Guadeloupe", GU = "Guam", GT = "Guatemala", GG = "Guernsey",
  GN = "Guinea", GW = "Guinea-Bissau", GY = "Guyana", HT = "Haiti", HM = "Heard Island and McDonald Islands",
  VA = "Holy See (Vatican City State)", HN = "Honduras", HK = "Hong Kong", HU = "Hungary", IS = "Iceland",
  IN = "India", ID = "Indonesia", IR = "Iran, Islamic Republic of", IQ = "Iraq", IE = "Ireland",
  IM = "Isle of Man", IL = "Israel", IT = "Italy", JM = "Jamaica", JP = "Japan", JE = "Jersey", JO = "Jordan",
  KZ = "Kazakhstan", KE = "Kenya", KI = "Kiribati", KP = "Korea, Democratic People's Republic of",
  KR = "Korea, Republic of", KW = "Kuwait", KG = "Kyrgyzstan", LA = "Lao People's Democratic Republic",
  LV = "Latvia", LB = "Lebanon", LS = "Lesotho", LR = "Liberia", LY = "Libya", LI = "Liechtenstein",
  LT = "Lithuania", LU = "Luxembourg", MO = "Macao", MK = "Macedonia, the Former Yugoslav Republic of",
  MG = "Madagascar", MW = "Malawi", MY = "Malaysia", MV = "Maldives", ML = "Mali", MT = "Malta",
  MH = "Marshall Islands", MQ = "Martinique", MR = "Mauritania", MU = "Mauritius", YT = "Mayotte",
  MX = "Mexico", FM = "Micronesia, Federated States of", MD = "Moldova, Republic of", MC = "Monaco",
  MN = "Mongolia", ME = "Montenegro", MS = "Montserrat", MA = "Morocco", MZ = "Mozambique", MM = "Myanmar",
  NA = "Namibia", NR = "Nauru", NP = "Nepal", NL = "Netherlands", NC = "New Caledonia", NZ = "New Zealand",
  NI = "Nicaragua", NE = "Niger", NG = "Nigeria", NU = "Niue", NF = "Norfolk Island",
  MP = "Northern Mariana Islands", NO = "Norway", OM = "Oman", PK = "Pakistan", PW = "Palau",
  PS = "Palestine, State of", PA = "Panama", PG = "Papua New Guinea", PY = "Paraguay", PE = "Peru",
  PH = "Philippines", PN = "Pitcairn", PL = "Poland", PT = "Portugal", PR = "Puerto Rico", QA = "Qatar",
  RE = "Réunion", RO = "Romania", RU = "Russian Federation", RW = "Rwanda", BL = "Saint Barthélemy",
  SH = "Saint Helena, Ascension and Tristan da Cunha", KN = "Saint Kitts and Nevis", LC = "Saint Lucia",
  MF = "Saint Martin (French part)", PM = "Saint Pierre and Miquelon",
  VC = "Saint Vincent and the Grenadines", WS = "Samoa", SM = "San Marino", ST = "Sao Tome and Principe",
  SA = "Saudi Arabia", SN = "Senegal", RS = "Serbia", SC = "Seychelles", SL = "Sierra Leone",
  SG = "Singapore", SX = "Sint Maarten (Dutch part)", SK = "Slovakia", SI = "Slovenia",
  SB = "Solomon Islands", SO = "Somalia", ZA = "South Africa",
  GS = "South Georgia and the South Sandwich Islands", SS = "South Sudan", ES = "Spain", LK = "Sri Lanka",
  SD = "Sudan", SR = "Suriname", SJ = "Svalbard and Jan Mayen", SZ = "Swaziland", SE = "Sweden",
  CH = "Switzerland", SY = "Syrian Arab Republic", TW = "Taiwan, Province of China", TJ = "Tajikistan",
  TZ = "Tanzania, United Republic of", TH = "Thailand", TL = "Timor-Leste", TG = "Togo", TK = "Tokelau",
  TO = "Tonga", TT = "Trinidad and Tobago", TN = "Tunisia", TR = "Turkey", TM = "Turkmenistan",
  TC = "Turks and Caicos Islands", TV = "Tuvalu", UG = "Uganda", UA = "Ukraine", AE = "United Arab Emirates",
  GB = "United Kingdom", US = "United States", UM = "United States Minor Outlying Islands", UY = "Uruguay",
  UZ = "Uzbekistan", VU = "Vanuatu", VE = "Venezuela, Bolivarian Republic of", VN = "Viet Nam",
  VG = "Virgin Islands, British", VI = "Virgin Islands, U.S.", WF = "Wallis and Futuna",
  EH = "Western Sahara", YE = "Yemen", ZM = "Zambia", ZW = "Zimbabwe", AP = "Asia/Pacific Region",
  EU = "Europe",
}

-- yt-dlp's ISO3166Utils.short2full: the country's name for its code, or nil.
function mmrl.country_name(code)
  if type(code) ~= "string" then return nil end
  return COUNTRIES[code:upper()]
end

-- yt-dlp's raise_geo_restricted, as YoutubeDL reports the error: the reason, the countries
-- where the video can be watched when the site says, and yt-dlp's advice. MMRL does not
-- retry with an address from one of those countries, as yt-dlp does unless told not to.
function mmrl.geo_restricted(text, video_id, options)
  text = text or "This video is not available from your location due to geo restriction"
  -- metadata_available: the page's details are still worth having, so with the host's
  -- --ignore-no-formats-error this only warns, and the adapter goes on without media.
  if options and options.metadata_available and mmrl.ignore_no_formats_error() then
    mmrl.warn(text)
    return
  end
  local countries = options and options.countries
  if type(countries) == "table" and countries ~= null and #countries > 0 then
    local names = {}
    for i, c in ipairs(countries) do names[i] = mmrl.country_name(c) or tostring(c) end
    text = text .. "\nThis video is available in " .. table.concat(names, ", ") .. "."
  end
  mmrl.fail(text .. "\nYou might want to use a VPN or a proxy server (with --proxy) to workaround.", video_id)
end

-- ---- Responses ----

-- The parameters of a header such as Content-Disposition, as Python's email package reads
-- them: name (lowercased, without RFC 2231's "*") to value, in order, with "filename*"
-- values decoded and marked as RFC 2231 ones.
local function header_params(value)
  local out, parts, cur, quoted, i = {}, {}, {}, false, 1
  while i <= #value do
    local c = ssub(value, i, i)
    if c == '\\' and quoted then
      cur[#cur + 1] = ssub(value, i, i + 1)
      i = i + 1
    elseif c == '"' then
      quoted = not quoted
      cur[#cur + 1] = c
    elseif c == ';' and not quoted then
      parts[#parts + 1] = concat(cur)
      cur = {}
    else
      cur[#cur + 1] = c
    end
    i = i + 1
  end
  parts[#parts + 1] = concat(cur)
  for n = 2, #parts do
    local p = parts[n]
    local eq = p:find('=', 1, true)
    if eq then
      local name = p:sub(1, eq - 1):match('^%s*(.-)%s*$'):lower()
      local v = p:sub(eq + 1):match('^%s*(.-)%s*$')
      if #v >= 2 and ssub(v, 1, 1) == '"' and ssub(v, -1) == '"' then
        v = gsub(ssub(v, 2, -2), '\\(.)', '%1')
      end
      local rfc2231 = false
      if ssub(name, -1) == '*' then
        name = ssub(name, 1, -2)
        local charset, rest = v:match("^([^']*)'[^']*'(.*)$")
        if charset then
          v = mmrl.urllib.unquote(rest)
          rfc2231 = true
        end
      end
      out[#out + 1] = { name = name, value = v, rfc2231 = rfc2231 }
    end
  end
  return out
end

-- yt-dlp's urlhandle_detect_ext: the extension of the file a response holds, from the file
-- name in Content-Disposition (RFC 2231's filename* first), then x-amz-meta-name, then
-- x-amz-meta-file-type, then the content type.
function mmrl.urlhandle_detect_ext(response, default)
  local headers = type(response) == 'table' and response.headers or {}
  local cd = headers['content-disposition']
  if type(cd) == 'string' then
    local filename
    for _, p in ipairs(header_params(cd)) do
      if p.name == 'filename' then
        filename = p.value
        if p.rfc2231 then break end
      end
    end
    if filename then
      local e = mmrl.determine_ext(filename:match('^%s*(.-)%s*$'), false)
      if e then return e end
    end
  end
  local amz = headers['x-amz-meta-name']
  if type(amz) == 'string' then
    local e = mmrl.determine_ext(amz, false)
    if e then return e end
  end
  local ft = headers['x-amz-meta-file-type']
  if type(ft) == 'string' and ft ~= '' then return ft end
  return mmrl.mimetype2ext(headers['content-type'], default)
end

-- ---- Info dictionaries, smuggled data, base64 ----

-- merge_dicts: for each key, the first value that is not None; an empty text gives way to
-- a later text.
function mmrl.merge_dicts(...)
  local merged = {}
  for i = 1, select('#', ...) do
    local d = select(i, ...)
    if type(d) == 'table' then
      for _, k in ipairs(mmrl.keys(d)) do
        local v = d[k]
        if v ~= nil and v ~= null and (merged[k] == nil or (type(v) == 'string' and merged[k] == '')) then
          merged[k] = v
        end
      end
    end
  end
  return merged
end

-- qualities: a function that gives an id's place in the list (its first place), or -1.
function mmrl.qualities(quality_ids)
  local map = {}
  for i, q in ipairs(quality_ids) do
    if map[q] == nil then map[q] = i - 1 end
  end
  return function(qid)
    if qid == nil then return -1 end
    return map[qid] or -1
  end
end

-- unsmuggle_url / smuggle_url: data passed along in a URL's fragment, as yt-dlp does
-- between its extractors.
function mmrl.unsmuggle_url(smug_url, default)
  if not smug_url:find('#__youtubedl_smuggle', 1, true) then return smug_url, default end
  local cut = last_index(smug_url, '#')
  local url, sdata = smug_url:sub(1, cut - 1), smug_url:sub(cut + 1)
  local jsond = mmrl.urllib.parse_qs(sdata).__youtubedl_smuggle[1]
  return url, mmrl.json_decode(jsond)
end

function mmrl.smuggle_url(url, data)
  local u, url_data = mmrl.unsmuggle_url(url, {})
  local all = mmrl.ordered()
  for _, k in ipairs(mmrl.keys(url_data)) do all[k] = url_data[k] end
  for _, k in ipairs(mmrl.keys(data)) do all[k] = data[k] end
  return u .. '#' .. mmrl.urllib.urlencode({ { '__youtubedl_smuggle', mmrl.json_encode(all) } })
end

local B64 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/'
local B64_INDEX = {}
for i = 1, 64 do B64_INDEX[B64:byte(i)] = i - 1 end

-- base64.b64encode, as text.
function mmrl.b64encode(s)
  local out = {}
  for i = 1, #s, 3 do
    local a, b, c = s:byte(i, i + 2)
    local n = a * 65536 + (b or 0) * 256 + (c or 0)
    local q = {}
    for j = 1, 4 do
      local v = (n >> (6 * (4 - j))) & 63
      q[j] = B64:sub(v + 1, v + 1)
    end
    if not b then q[3], q[4] = '=', '=' elseif not c then q[4] = '=' end
    out[#out + 1] = concat(q)
  end
  return concat(out)
end

-- base64.b64decode without validation, as Python 3.13's binascii reads it: characters
-- outside the alphabet are left out, padding only has to complete the last group, and a
-- group left short is binascii.Error. `urlsafe` reads - and _ as + and /.
function mmrl.b64decode(s, urlsafe)
  if urlsafe then s = s:gsub('-', '+'):gsub('_', '/') end
  local out, quad, left, pads, count = {}, 0, 0, 0, 0
  for i = 1, #s do
    local c = s:byte(i)
    if c == 61 then
      if quad >= 2 then pads = pads + 1 end
    else
      local v = B64_INDEX[c]
      if v then
        count = count + 1
        pads = 0
        if quad == 0 then
          quad, left = 1, v
        elseif quad == 1 then
          out[#out + 1] = string.char(((left << 2) | (v >> 4)) & 255)
          quad, left = 2, v & 15
        elseif quad == 2 then
          out[#out + 1] = string.char(((left << 4) | (v >> 2)) & 255)
          quad, left = 3, v & 3
        else
          out[#out + 1] = string.char(((left << 6) | v) & 255)
          quad, left = 0, 0
        end
      end
    end
  end
  if quad ~= 0 and not (quad >= 2 and quad + pads >= 4) then
    if quad == 1 then
      error('binascii.Error: Invalid base64-encoded string: number of data characters (' .. count ..
        ') cannot be 1 more than a multiple of 4', 0)
    end
    error('binascii.Error: Incorrect padding', 0)
  end
  return concat(out)
end

-- jwt_decode_hs256: the payload of a JSON web token, unchecked.
function mmrl.jwt_decode_hs256(jwt)
  local parts = {}
  for p in (jwt .. '.'):gmatch('([^.]*)%.') do parts[#parts + 1] = p end
  if #parts ~= 3 then error('ValueError: not enough values to unpack', 0) end
  return mmrl.json_decode(mmrl.b64decode(parts[2] .. '===', true))
end

-- ---- JSON-LD ----

local JSON_LD_RE = [[(?is)<script[^>]+type=(["']?)application/ld\+json\1[^>]*>\s*(?P<json_ld>{.+?}|\[.+?\])\s*</script>]]

local function is_list(v)
  return type(v) == 'table' and v ~= null and (v[1] ~= nil or mmrl.json_encode(v):sub(1, 1) == '[')
end

local function variadic(v)
  if is_list(v) then return v end
  return { v }
end

local function is_dict(v)
  return type(v) == 'table' and v ~= null and not is_list(v)
end

local function json_ld_types(e)
  if not is_dict(e) then return { nil } end
  local t = e['@type']
  if t == null then t = nil end
  return variadic(t)
end

local function is_type(e, ...)
  local types = json_ld_types(e)
  for i = 1, select('#', ...) do
    local want = select(i, ...)
    for _, t in ipairs(types) do
      if t == want then return true end
    end
  end
  return false
end

local function unescape(v)
  if type(v) == 'string' then return mmrl.html_unescape(v) end
  return nil
end

local function nn(v)
  if v == null then return nil end
  return v
end

-- _yield_json_ld: each JSON-LD object of the page. With options.default set, or fatal =
-- false, what does not parse is left out (with a warning when there is no default);
-- otherwise it is yt-dlp's error.
function mmrl.yield_json_ld(html, video_id, options)
  local o = options or {}
  local has_default = o.default ~= nil
  local fatal = o.fatal == nil or o.fatal
  if has_default then fatal = false end
  local found = {}
  if not fatal and type(html) ~= 'string' then return found end
  for m in mmrl.re_gmatch(JSON_LD_RE, html) do
    local ok, item = pcall(mmrl.json_decode, m.json_ld, { strict = false })
    if not ok then
      if fatal then mmrl.fail('Failed to parse JSON', video_id, UNEXPECTED) end
      if not has_default then mmrl.warn('Failed to parse JSON: ' .. tostring(item), video_id) end
    else
      for _, e in ipairs(variadic(item)) do
        if is_dict(e) then found[#found + 1] = e end
      end
    end
  end
  return found
end

local INTERACTION_TYPE_MAP = {
  CommentAction = 'comment', AgreeAction = 'like', DisagreeAction = 'dislike', LikeAction = 'like',
  DislikeAction = 'dislike', ListenAction = 'view', WatchAction = 'view', ViewAction = 'view',
}

-- _json_ld: yt-dlp's reading of JSON-LD objects, with yt-dlp's field names (url, ext,
-- filesize, tbr, width and height included; an adapter keeps those it can use).
-- options.expected_type is the one @type to read.
function mmrl.json_ld(json_ld, video_id, options)
  local o = options or {}
  local expected_type = o.expected_type
  if type(json_ld) == 'string' then
    local ok, v = pcall(mmrl.json_decode, json_ld, { strict = false })
    if not ok then
      if o.fatal == false then return {} end
      error(v, 0)
    end
    json_ld = v
  end
  if json_ld == nil or json_ld == null or (type(json_ld) == 'table' and next(json_ld) == nil) then return {} end
  local info = {}

  local function extract_interaction_statistic(e)
    local stats = nn(e.interactionStatistic)
    if is_dict(stats) then stats = { stats } end
    if not is_list(stats) then return end
    for _, is_e in ipairs(stats) do
      if is_type(is_e, 'InteractionCounter') then
        local it = nn(is_e.interactionType)
        if is_dict(it) then it = nn(it['@type']) end
        if type(it) == 'table' then it = nil end
        it = mmrl.str_or_none(it)
        if it then
          local count = mmrl.str_to_int(nn(is_e.userInteractionCount))
          if count ~= nil then
            local last = it:match('([^/]*)$')
            local kind = INTERACTION_TYPE_MAP[last]
            if kind and info[kind .. '_count'] == nil then info[kind .. '_count'] = count end
          end
        end
      end
    end
  end

  local function extract_chapter_information(e)
    local chapters = {}
    local parts = nn(e.hasPart)
    if parts == nil or parts == false or parts == '' then parts = {} end
    for _, part in ipairs(variadic(parts)) do
      if is_dict(part) and part['@type'] == 'Clip' then
        chapters[#chapters + 1] = { title = nn(part.name), start_time = nn(part.startOffset), end_time = nn(part.endOffset) }
      end
    end
    local function falsy(v) return v == nil or v == false or v == 0 or v == '' end
    for idx = 1, #chapters - 1 do
      local last_c = idx == 1 and { end_time = 0 } or chapters[idx - 1]
      local current_c, next_c = chapters[idx], chapters[idx + 1]
      if falsy(current_c.end_time) then current_c.end_time = next_c.start_time end
      if falsy(current_c.start_time) then current_c.start_time = last_c.end_time end
      if current_c.title == nil or current_c.start_time == nil or current_c.end_time == nil then
        mmrl.warn('Chapter ' .. (idx - 1) .. ' contains broken data. Not extracting chapters')
        return
      end
    end
    if #chapters > 0 then
      local last = chapters[#chapters]
      if falsy(last.end_time) then last.end_time = info.duration end
      info.chapters = chapters
    end
  end

  local function extract_video_object(e)
    local author = nn(e.author)
    local thumbnails = {}
    for _, key in ipairs({ 'thumbnailUrl', 'thumbnailURL', 'thumbnail_url' }) do
      local v = nn(e[key])
      local candidates = { v }
      if is_list(v) then
        for _, x in ipairs(v) do candidates[#candidates + 1] = x end
      elseif is_dict(v) then
        for _, k in ipairs(mmrl.keys(v)) do candidates[#candidates + 1] = v[k] end
      end
      for _, c in ipairs(candidates) do
        if type(c) == 'string' then
          local u = mmrl.html_unescape(c)
          if u:sub(1, 2) == '//' then u = 'https:' .. u end
          u = mmrl.url_or_none(u)
          if u then thumbnails[#thumbnails + 1] = { url = u } end
        end
      end
    end
    local keywords = nn(e.keywords)
    local tags
    if type(keywords) == 'string' then
      tags = {}
      for t in (keywords .. ','):gmatch('(.-),') do tags[#tags + 1] = t end
    end
    local by_artist = nn(e.byArtist)
    local fields = {
      url = mmrl.url_or_none(nn(e.contentUrl)),
      ext = mmrl.mimetype2ext(nn(e.encodingFormat)),
      title = unescape(nn(e.name)),
      description = unescape(nn(e.description)),
      thumbnails = thumbnails,
      duration = mmrl.parse_duration(nn(e.duration)),
      timestamp = mmrl.unified_timestamp(nn(e.uploadDate)),
      uploader = is_dict(author) and nn(author.name) or (type(author) == 'string' and author or nil),
      artist = is_dict(by_artist) and type(by_artist.name) == 'string' and by_artist.name or nil,
      filesize = mmrl.int_or_none(mmrl.float_or_none(nn(e.contentSize))),
      tbr = mmrl.int_or_none(nn(e.bitrate)),
      width = mmrl.int_or_none(nn(e.width)),
      height = mmrl.int_or_none(nn(e.height)),
      view_count = mmrl.int_or_none(nn(e.interactionCount)),
      tags = tags,
    }
    for _, k in ipairs({ 'url', 'ext', 'title', 'description', 'thumbnails', 'duration', 'timestamp', 'uploader',
      'artist', 'filesize', 'tbr', 'width', 'height', 'view_count', 'tags' }) do
      info[k] = fields[k]
    end
    if is_type(e, 'AudioObject') then
      info.vcodec = 'none'
      info.abr = mmrl.int_or_none(nn(e.bitrate))
    end
    extract_interaction_statistic(e)
    extract_chapter_information(e)
  end

  local function traverse(list, at_top_level)
    for _, e in ipairs(variadic(list)) do
      if is_dict(e) then
        local skip = at_top_level and e['@context'] == nil
        if not skip and at_top_level then
          local ks = mmrl.keys(e)
          if #ks == 2 and e['@context'] ~= nil and e['@graph'] ~= nil then
            traverse(nn(e['@graph']), false)
            skip = true
          end
        end
        if not skip and expected_type ~= nil and not is_type(e, expected_type) then skip = true end
        if not skip then
          local stop = false
          local ar = nn(e.aggregateRating)
          local rating = is_dict(ar) and mmrl.float_or_none(nn(ar.ratingValue)) or nil
          if rating ~= nil then info.average_rating = rating end
          local handled_video = false
          if is_type(e, 'TVEpisode', 'Episode', 'PodcastEpisode') then
            local episode_name = unescape(nn(e.name))
            info.episode = episode_name
            info.episode_number = mmrl.int_or_none(nn(e.episodeNumber))
            info.description = unescape(nn(e.description))
            if (info.title == nil or info.title == '') and episode_name and episode_name ~= '' then info.title = episode_name end
            local season = nn(e.partOfSeason)
            if is_type(season, 'TVSeason', 'Season', 'CreativeWorkSeason') then
              info.season = unescape(nn(season.name))
              info.season_number = mmrl.int_or_none(nn(season.seasonNumber))
            end
            local series = nn(e.partOfSeries)
            if series == nil or series == false or (type(series) == 'table' and next(series) == nil) or series == '' then
              series = nn(e.partOfTVSeries)
            end
            if is_type(series, 'TVSeries', 'Series', 'CreativeWorkSeries') then info.series = unescape(nn(series.name)) end
          elseif is_type(e, 'Movie') then
            info.title = unescape(nn(e.name))
            info.description = unescape(nn(e.description))
            info.duration = mmrl.parse_duration(nn(e.duration))
            info.timestamp = mmrl.unified_timestamp(nn(e.dateCreated))
          elseif is_type(e, 'Article', 'NewsArticle') then
            info.timestamp = mmrl.parse_iso8601(nn(e.datePublished))
            info.title = unescape(nn(e.headline))
            local body = nn(e.articleBody)
            if body == nil or body == '' or body == false then body = nn(e.description) end
            info.description = unescape(body)
            local video, subject = nn(e.video), nn(e.subjectOf)
            local first_video = is_list(video) and video[1] or nil
            local first_subject = is_list(subject) and subject[1] or nil
            if is_type(first_video, 'VideoObject') then
              extract_video_object(first_video)
            elseif is_type(first_subject, 'VideoObject') then
              extract_video_object(first_subject)
            end
          elseif is_type(e, 'VideoObject', 'AudioObject') then
            extract_video_object(e)
            handled_video = true
            if expected_type ~= nil then stop = true end
          end
          if not handled_video then
            local video = nn(e.video)
            if is_type(video, 'VideoObject') then extract_video_object(video) end
            if expected_type ~= nil then stop = true end
          end
          if stop then break end
        end
      end
    end
  end

  traverse(json_ld, true)
  return info
end

-- _search_json_ld: what JSON-LD in the page says about the video. With options.default
-- set, that is returned when the page says nothing; otherwise yt-dlp's warning (fatal =
-- false) or error.
function mmrl.search_json_ld(html, video_id, options)
  local o = copy(options)
  local found = mmrl.yield_json_ld(html, video_id, { fatal = o.fatal, default = o.default })
  local info = mmrl.json_ld(found, video_id, { expected_type = o.expected_type })
  if next(info) ~= nil then return info end
  if o.default ~= nil then return o.default end
  if o.fatal == false then
    mmrl.warn('unable to extract JSON-LD ', nil, { report = true })
    return {}
  end
  mmrl.fail('Unable to extract JSON-LD', video_id, UNEXPECTED)
end
