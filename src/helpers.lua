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
mmrl._py_int, mmrl._py_float, mmrl._py_strip = nil, nil, nil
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
  mmrl.warn('unable to extract ' .. tostring(name), o.video_id)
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
  if fatal then mmrl.fail('Unable to extract ' .. tostring(name) .. ' - Failed to parse JSON', o.video_id, UNEXPECTED) end
  if not has_default then
    mmrl.warn('Unable to extract ' .. tostring(name) .. ' - Failed to parse JSON: ' .. tostring(value), o.video_id)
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
