-- Built-in generic discovery. MMRL runs this when no adapter lists the
-- URL's host. It handles a link straight to a media file or playlist, and a
-- page that names its media in plain HTML: <video>, <audio> and <source>
-- tags, Open Graph and Twitter card tags, and JSON-LD VideoObject or
-- AudioObject data. HLS, DASH and Smooth Streaming manifests are read into
-- their formats. Sites that build their player in script need an adapter.

local MAX_PAGE_BYTES = 4 * 1024 * 1024
local MAX_MANIFEST_BYTES = 8 * 1024 * 1024
local MAX_PAGE_MANIFESTS = 4

local MEDIA_EXTENSIONS = {
  mp4 = "video", m4v = "video", webm = "video", mkv = "video", mov = "video",
  avi = "video", flv = "video", ts = "video", ["3gp"] = "video", ogv = "video",
  m3u8 = "video", mpd = "video",
  mp3 = "audio", m4a = "audio", aac = "audio", ogg = "audio", oga = "audio",
  opus = "audio", flac = "audio", wav = "audio", weba = "audio",
}

local function trim(s)
  return (s:gsub("^%s+", ""):gsub("%s+$", ""))
end

local function clean_text(s)
  if not s then return nil end
  s = trim(mmrl.html_unescape(s):gsub("%s+", " "))
  if s == "" or not utf8.len(s) then return nil end
  if #s > 4000 then
    s = s:sub(1, 4000)
    while not utf8.len(s) do s = s:sub(1, -2) end
  end
  return s
end

-- The extension of a URL's last path segment, lowercased.
local function url_ext(url)
  local path = url:match("^[%a][%w+.-]*://[^/?#]*([^?#]*)") or ""
  local ext = path:match("%.([%w]+)$")
  return ext and ext:lower()
end

-- What a media type says: kind and protocol, or nil if it is not media.
local function classify_type(mime)
  if not mime then return nil end
  mime = mime:lower():match("^%s*([^;%s]+)")
  if not mime then return nil end
  if mime:find("mpegurl", 1, true) then return "video", "hls" end
  if mime == "application/dash+xml" then return "video", "dash" end
  if mime == "application/vnd.ms-sstr+xml" then return "video", "ism" end
  local top = mime:match("^(%a+)/")
  if top == "video" or top == "audio" then return top, "http" end
  return nil
end

local function classify_ext(ext, url)
  if url and url:lower():match("^[^?#]*%.isml?/manifest$") then return "video", "ism" end
  local kind = ext and MEDIA_EXTENSIONS[ext]
  if not kind then return nil end
  if ext == "m3u8" then return kind, "hls" end
  if ext == "mpd" then return kind, "dash" end
  return kind, "http"
end

-- Reads the attributes of one tag into a table with lowercase names.
local function parse_attrs(s)
  local attrs = {}
  local pos = 1
  while true do
    local name_start, name_end, name = s:find("([^%s\"'>/=]+)", pos)
    if not name_start then break end
    name = name:lower()
    pos = name_end + 1
    local eq = s:match("^%s*=%s*", pos)
    local value = ""
    if eq then
      pos = pos + #eq
      local q = s:sub(pos, pos)
      if q == '"' or q == "'" then
        local close = s:find(q, pos + 1, true)
        if not close then close = #s + 1 end
        value = s:sub(pos + 1, close - 1)
        pos = close + 1
      else
        local v = s:match("^[^%s>]*", pos)
        value = v
        pos = pos + #v
      end
    end
    if attrs[name] == nil then attrs[name] = mmrl.html_unescape(value) end
  end
  return attrs
end

local function positive_int(v)
  local n = tonumber(v)
  if n and n > 0 and n <= 1000000 then return math.floor(n) end
  return nil
end

-- Collects media without duplicates, in the order found.
local function collector(base)
  local list, seen = {}, {}
  local self = {}
  function self.add(raw_url, info)
    if type(raw_url) ~= "string" then return end
    local url = mmrl.resolve_url(base, trim(raw_url))
    if not url then return end
    url = url:gsub("#.*$", "")
    if seen[url] then return end
    local kind, protocol = classify_type(info.mime_type)
    if not kind then kind, protocol = classify_ext(url_ext(url), url) end
    if info.kind then kind = info.kind end
    if not kind then return end
    seen[url] = true
    local ext = url_ext(url)
    if ext and (#ext > 16 or not ext:match("^%w+$")) then ext = nil end
    -- Keep a media type only when it describes media, not an HTML player page.
    local mime = info.mime_type and info.mime_type:lower():match("^%s*([^;%s]+)")
    if mime and not classify_type(mime) and not mime:match("^image/") then mime = nil end
    if mime and (#mime > 127 or not mime:find("/", 1, true) or not mime:match("^[%w!#$&^_.+/-]+$")) then mime = nil end
    list[#list + 1] = {
      kind = kind,
      url = url,
      protocol = protocol,
      ext = ext,
      mime_type = mime,
      width = positive_int(info.width),
      height = positive_int(info.height),
      format_id = info.format_id,
    }
  end
  function self.list() return list end
  return self
end

-- Collects embedded player pages that another adapter handles, in page order.
local function embed_collector(base, page_url)
  local list, seen = {}, { [page_url] = true }
  local self = {}
  function self.add(raw_url)
    if type(raw_url) ~= "string" then return end
    local url = mmrl.resolve_url(base, trim(raw_url))
    if not url or seen[url] then return end
    seen[url] = true
    if mmrl.adapter_for(url) then list[#list + 1] = url end
  end
  function self.list() return list end
  return self
end

local function from_tags(html, lower, add, embed)
  local current -- the open <video> or <audio> tag, for its <source> children
  local current_attrs
  local pos = 1
  while true do
    local s, e, slash, name = lower:find("<(/?)([%a][%w:-]*)", pos)
    if not s then break end
    local close = lower:find(">", e + 1, true)
    if not close then break end
    local attrs_text = html:sub(e + 1, close - 1)
    pos = close + 1
    if name == "script" and slash == "" then
      local finish = lower:find("</script", pos, true)
      pos = finish or #lower + 1
    elseif slash == "/" then
      if name == current then current = nil end
    elseif name == "video" or name == "audio" then
      current = name
      current_attrs = parse_attrs(attrs_text)
      local a = current_attrs
      if a.src then add(a.src, { kind = name, mime_type = a.type, width = a.width, height = a.height }) end
    elseif name == "iframe" or name == "embed" then
      local a = parse_attrs(attrs_text)
      if a.src then embed(a.src) end
    elseif name == "source" and current then
      local a = parse_attrs(attrs_text)
      if a.src then
        add(a.src, {
          kind = current,
          mime_type = a.type,
          width = a.width or current_attrs.width,
          height = a.height or current_attrs.height,
        })
      end
    end
  end
end

-- Returns a map of lowercase meta property/name -> list of contents, in order.
local function read_meta(html, lower)
  local meta = {}
  local pos = 1
  while true do
    local s, e = lower:find("<meta[%s/][^>]*>", pos)
    if not s then break end
    pos = e + 1
    local a = parse_attrs(html:sub(s + 5, e - 1))
    local key = a.property or a.name or a.itemprop
    if key and a.content then
      key = key:lower()
      meta[key] = meta[key] or {}
      table.insert(meta[key], a.content)
    end
  end
  return meta
end

local function first(meta, ...)
  for _, key in ipairs({ ... }) do
    local v = meta[key]
    if v and v[1] and trim(v[1]) ~= "" then return v[1] end
  end
  return nil
end

local function from_open_graph(meta, add, embed)
  local info = {
    mime_type = first(meta, "og:video:type"),
    width = first(meta, "og:video:width"),
    height = first(meta, "og:video:height"),
  }
  local urls, seen = {}, {}
  for _, key in ipairs({ "og:video:secure_url", "og:video:url", "og:video" }) do
    for _, url in ipairs(meta[key] or {}) do
      url = trim(url)
      if url ~= "" and not seen[url] then
        seen[url] = true
        urls[#urls + 1] = url
      end
    end
  end
  -- og:video often points at an HTML player page, so take a URL only when its
  -- extension says it is media, or when it is the only one and og:video:type does.
  for _, url in ipairs(urls) do
    if classify_ext(url_ext(url)) then
      add(url, info)
    elseif #urls == 1 and classify_type(info.mime_type) then
      add(url, info)
    else
      embed(url) -- A player page, which an adapter may know.
    end
  end
  for _, url in ipairs(meta["twitter:player"] or {}) do embed(url) end
  local audio_type = first(meta, "og:audio:type")
  for _, key in ipairs({ "og:audio:secure_url", "og:audio:url", "og:audio" }) do
    for _, url in ipairs(meta[key] or {}) do
      add(url, { kind = "audio", mime_type = audio_type })
    end
  end
  local stream = first(meta, "twitter:player:stream")
  if stream then
    add(stream, {
      mime_type = first(meta, "twitter:player:stream:content_type"),
      width = first(meta, "twitter:player:width"),
      height = first(meta, "twitter:player:height"),
    })
  end
  local content_url = first(meta, "contenturl")
  if content_url then add(content_url, {}) end
end

local function walk_json_ld(node, add, depth)
  if type(node) ~= "table" or depth > 32 then return end
  local kind = node["@type"]
  if type(kind) == "table" then kind = kind[1] end
  if kind == "VideoObject" or kind == "AudioObject" then
    local url = node.contentUrl or node.contentURL
    if type(url) == "string" then
      add(url, {
        kind = kind == "AudioObject" and "audio" or "video",
        mime_type = type(node.encodingFormat) == "string" and node.encodingFormat:find("/", 1, true) and node.encodingFormat or nil,
        width = type(node.width) == "table" and node.width.value or node.width,
        height = type(node.height) == "table" and node.height.value or node.height,
      })
    end
  end
  -- Visit children in a fixed order so results do not depend on table layout.
  local keys = {}
  for k, v in pairs(node) do
    if type(v) == "table" and k ~= "@context" then keys[#keys + 1] = k end
  end
  table.sort(keys, function(a, b)
    if type(a) == type(b) then return a < b end
    return type(a) == "number"
  end)
  for _, k in ipairs(keys) do walk_json_ld(node[k], add, depth + 1) end
end

local function from_json_ld(html, lower, add)
  local pos = 1
  local names = {}
  while true do
    local s, e = lower:find("<script[^>]*>", pos)
    if not s then break end
    local finish = lower:find("</script", e + 1, true)
    if not finish then break end
    pos = finish + 1
    local attrs = parse_attrs(html:sub(s + 7, e - 1))
    if attrs.type and attrs.type:lower():find("ld+json", 1, true) then
      local ok, data = pcall(mmrl.json_decode, html:sub(e + 1, finish - 1))
      if ok then
        walk_json_ld(data, add, 0)
        if type(data) == "table" then
          local name = data.name or data.headline
          if type(name) == "string" then names[#names + 1] = name end
        end
      end
    end
  end
  return names[1]
end

local function page_title(html, lower, meta)
  local title = first(meta, "og:title", "twitter:title")
  if not title then
    local s, e = lower:find("<title[^>]*>")
    if s then
      local finish = lower:find("</title", e + 1, true)
      if finish then title = html:sub(e + 1, finish - 1) end
    end
  end
  return clean_text(title)
end

local function base_url(html, lower, page_url)
  local s, e = lower:find("<base[%s/][^>]*>")
  if s then
    local a = parse_attrs(html:sub(s + 5, e - 1))
    local resolved = a.href and mmrl.resolve_url(page_url, trim(a.href))
    if resolved then return resolved end
  end
  return page_url
end

-- Reads a manifest into its formats, the way yt-dlp's generic extractor does:
-- ids start "hls", "dash" or "mss". Returns media and subtitles, or nil.
local PARSERS = {
  hls = { fn = "m3u8_formats", id = "hls" },
  dash = { fn = "mpd_formats", id = "dash" },
  ism = { fn = "ism_formats", id = "mss" },
}

local function manifest_formats(protocol, body, url, id)
  local parser = PARSERS[protocol]
  if not parser then return nil end
  local media, subtitles = mmrl[parser.fn](body, url, { id = id or parser.id })
  if not media or #media == 0 then return nil end
  return media, subtitles
end

-- Adds one manifest's formats and subtitles, skipping format ids already used.
local function merge_formats(into, ids, subs, media, subtitles)
  for _, m in ipairs(media) do
    if not m.format_id or not ids[m.format_id] then
      if m.format_id then ids[m.format_id] = true end
      into[#into + 1] = m
    end
  end
  for lang, tracks in pairs(subtitles or {}) do
    subs[lang] = subs[lang] or {}
    for _, t in ipairs(tracks) do
      if #subs[lang] < 32 then subs[lang][#subs[lang] + 1] = t end
    end
  end
end

-- Swaps manifest links found on a page for their formats, fetching at most a few.
local function expand_manifests(media)
  local out, ids, subs, fetched = {}, {}, {}, 0
  local counts = {}
  for _, m in ipairs(media) do
    local expanded = false
    if PARSERS[m.protocol] and fetched < MAX_PAGE_MANIFESTS then
      fetched = fetched + 1
      local ok, r = pcall(mmrl.fetch, m.url, { max_bytes = MAX_MANIFEST_BYTES, require_ok = true })
      if ok and r and not r.truncated then
        counts[m.protocol] = (counts[m.protocol] or 0) + 1
        local id = PARSERS[m.protocol].id
        if counts[m.protocol] > 1 then id = id .. "-" .. counts[m.protocol] end
        local formats, subtitles = manifest_formats(m.protocol, r.body, r.url, id)
        if formats then
          merge_formats(out, ids, subs, formats, subtitles)
          expanded = true
        end
      end
    end
    if not expanded and m.protocol ~= "ism" then out[#out + 1] = m end
  end
  if next(subs) == nil then subs = nil end
  return out, subs
end

-- yt-dlp's unquote(os.path.splitext(url_basename(url))[0]).
local function file_title(url)
  local path = url:match("^[%a][%w+.-]*://[^/?#]*([^?#]*)") or url:match("^([^?#]*)") or ""
  path = path:gsub("^/+", ""):gsub("/+$", "")
  local name = path:match("([^/]*)$") or ""
  local leading = #(name:match("^%.*"))
  local dot
  for i = #name, leading + 1, -1 do
    if name:sub(i, i) == "." then dot = i break end
  end
  if dot then name = name:sub(1, dot - 1) end
  name = name:gsub("%%(%x%x)", function(h) return string.char(tonumber(h, 16)) end)
  if name == "" then return nil end
  return name
end

-- yt-dlp names a direct link's one format after its content type, as "mp4" for "video/mp4".
local function direct_format_id(content_type)
  local ct = (content_type or ""):lower()
  local id = ct:match("^video/([^;%s]+)") or ct:match("^audio/([^;%s]+)")
  if id then return id end
  for _, sub in ipairs({ "ogg", "vnd.apple.mpegurl", "x-mpegurl", "mpegurl" }) do
    local rest = ct:match("^application/(.*)$")
    if rest and (rest == sub or rest:sub(1, #sub + 1) == sub .. ";" or rest:sub(1, #sub + 1) == sub .. " ") then return sub end
  end
  return nil
end

return {
  name = "generic",

  extract = function(url)
    local r = mmrl.fetch(url, {
      max_bytes = MAX_PAGE_BYTES, truncate = true, require_ok = true,
      note = "Unable to download webpage", video_id = file_title(url),
    })

    -- A link straight to a media file, playlist or picture.
    local kind, protocol = classify_type(r.content_type)
    if not kind and r.content_type and r.content_type:match("^image/") then kind, protocol = "image", "http" end
    if not kind and (r.content_type == nil or r.content_type == "application/octet-stream" or r.content_type == "binary/octet-stream") then
      kind, protocol = classify_ext(url_ext(r.url), r.url)
    end
    if kind then
      if PARSERS[protocol] and not r.truncated then
        local media, subtitles = manifest_formats(protocol, r.body, r.url)
        if media then
          if next(subtitles) == nil then subtitles = nil end
          return { title = file_title(r.url), media = media, subtitles = subtitles }
        end
      end
      if protocol == "ism" then return nil end
      local found = collector(r.url)
      found.add(r.url, { kind = kind, mime_type = r.content_type, format_id = direct_format_id(r.content_type) or "0" })
      return { title = file_title(r.url), media = found.list() }
    end
    if r.content_type and not r.content_type:find("html", 1, true) then
      return nil
    end

    local html = r.body
    local lower = html:lower()
    local base = base_url(html, lower, r.url)
    local found = collector(base)
    local embeds = embed_collector(base, r.url)
    local meta = read_meta(html, lower)

    from_tags(html, lower, found.add, embeds.add)
    from_open_graph(meta, found.add, embeds.add)
    local ld_name = from_json_ld(html, lower, found.add)
    local title = page_title(html, lower, meta) or clean_text(ld_name)

    local media, subtitles = expand_manifests(found.list())
    if #media > 0 then return { title = title, media = media, subtitles = subtitles } end

    -- No media of its own: follow players embedded from sites an adapter knows.
    local players = embeds.list()
    if #players == 1 then return { type = "url", url = players[1] } end
    if #players > 1 then
      local entries = {}
      for i, url in ipairs(players) do entries[i] = { type = "url", url = url } end
      return { type = "playlist", title = title, entries = entries }
    end
    return nil
  end,
}
