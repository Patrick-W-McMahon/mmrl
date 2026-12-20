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
