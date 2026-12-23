-- Telewebion episodes (telewebion.ir/episode/<id>): the episode from Telewebion's GraphQL API and its channel's HLS
-- playlist, as yt-dlp's TelewebionIE reads them.

local VALID = { [[https?://(?:www\.)?telewebion\.ir/episode/(?P<id>(?:0x[a-fA-F\d]+|\d+))]] }

-- The episode query, word for word as yt-dlp sends it.
local QUERY = "\nqueryEpisode(filter: {EpisodeID: $EpisodeId}, first: 1) {\n  title\n  program {\n    ProgramID\n    title\n  }\n  image\n  view_count\n  duration\n  started_at\n  created_at\n  channel {\n    ChannelID\n    name\n    descriptor\n  }\n  tags {\n    name\n  }\n}\n"

local function is_dict(x) return type(x) == "table" and x ~= mmrl.null and (next(x) == nil or #x == 0) end

local function nonnull(v) if v == mmrl.null then return nil end return v end

-- Python's obj[k] on JSON: a KeyError becomes yt-dlp's extractor error for `id`, or with no id the bare KeyError.
local function key(obj, k, id)
  if not is_dict(obj) or obj[k] == nil then
    if id == nil then mmrl.fail("'" .. k .. "'", nil, { bare = true }) end
    -- The link has no id group, so yt-dlp's error names no id (`id` false).
    mmrl.fail((id and (id .. ": ") or "") .. "An extractor error has occurred. (caused by KeyError('" .. k .. "'))", nil,
      { expected = false, bare = true })
  end
  return obj[k]
end

local function get(obj, k) if not is_dict(obj) then return nil end return nonnull(obj[k]) end

local function str(v) if type(v) == "string" then return v end return nil end

-- _download_json: the API's JSON, fatal.
local function download_json(url, id, opts)
  mmrl.report(id .. ": Downloading JSON metadata")
  local o = { require_ok = true, note = "Unable to download JSON metadata", video_id = id }
  for k, v in pairs(opts or {}) do o[k] = v end
  local body = mmrl.fetch(url, o).body
  return mmrl.parse_json(body, id)
end


local function py_str(v)
  if v == mmrl.null then return "None" end
  if v == true then return "True" end
  if v == false then return "False" end
  if math.type(v) == "integer" then return tostring(v) end
  if type(v) == "number" then return mmrl.str_or_none(v) end
  if type(v) == "table" then return nil end
  return tostring(v)
end

local function is_list(x) return type(x) == "table" and x ~= mmrl.null and (next(x) == nil or #x > 0) end

-- _extract_m3u8_formats_and_subtitles: the HLS playlist's formats and subtitles. `fatal` false keeps going without them.
local function m3u8(url, id, opts)
  opts = opts or {}
  mmrl.report(id .. ": Downloading m3u8 information")
  local r = mmrl.fetch(url, { require_ok = true, fatal = opts.fatal, note = "Failed to download m3u8 information", video_id = id })
  if not r then return {}, nil end
  local media, subs = mmrl.m3u8_formats(r.body, r.url, { ext = not opts.no_ext and "mp4" or nil, id = opts.id })
  return media or {}, subs
end

-- Python's `a or b` on JSON values.
local function truthy(v)
  if v == nil or v == mmrl.null or v == false or v == 0 or v == "" then return false end
  if type(v) == "table" and next(v) == nil then return false end
  return true
end

-- yt-dlp's parse_resolution.

-- _merge_subtitles: each language's tracks after the ones already there.
local function merge_subs(target, subs)
  for _, lang in ipairs(subs and mmrl.keys(subs) or {}) do
    local have = target[lang] or {}
    for _, t in ipairs(subs[lang]) do have[#have + 1] = t end
    target[lang] = have
  end
end

local function type_name(v)
  if v == nil or v == mmrl.null then return "NoneType" end
  if type(v) == "boolean" then return "bool" end
  if math.type(v) == "integer" then return "int" end
  if type(v) == "number" then return "float" end
  if type(v) == "string" then return "str" end
  if is_list(v) then return "list" end
  return "dict"
end

local function str_only(v) if type(v) == "string" then return v end end

-- format_field(template=t, default=None): nothing for None or "", else the template filled in.
local function fmt(template, v)
  if v == nil or v == "" then return nil end
  return (template:gsub("%%s", function() return py_str(v) end))
end

-- _call_graphql_api: one query, posted as compact JSON; errors in the reply stop the extraction.
local function graphql(operation, id, query, var_name, var_type, var_value)
  local q = "query " .. operation .. "($" .. var_name .. ": " .. var_type .. ") @cacheControl(maxAge: 60) {" .. query .. "\n}\n"
  local body = '{"operationName":' .. mmrl.json_encode(operation) .. ',"query":' .. mmrl.json_encode(q) .. ',"variables":{'
    .. mmrl.json_encode(var_name) .. ':' .. mmrl.json_encode(var_value) .. '}}'
  mmrl.report(id .. ": Downloading GraphQL JSON metadata")
  local r = mmrl.fetch("https://graph.telewebion.ir/graphql", {
    method = "POST", body = body,
    headers = { ["Content-Type"] = "application/json", Accept = "application/json" },
    require_ok = true, note = "Unable to download JSON metadata", video_id = id,
  })
  local result = mmrl.parse_json(r.body, id)
  local errors = get(result, "errors")
  if not truthy(result) or truthy(errors) then
    local messages = {}
    for _, e in ipairs(is_list(errors) and errors or {}) do
      local msg = str_only(get(e, "message"))
      if msg then messages[#messages + 1] = msg end
    end
    local message = table.concat(messages, ", ")
    if message == "" then message = "Unknown GraphQL API error" end
    mmrl.fail(message, id, { expected = false })
  end
  return key(result, "data", id)
end

return {
  name = "Telewebion",
  hosts = { "telewebion.ir", "www.telewebion.ir" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local temp_id = m.id
    local video_id = temp_id
    if video_id:sub(1, 2) ~= "0x" then video_id = string.format("0x%x", math.tointeger(tonumber(video_id))) end
    local data = graphql("getEpisodeDetail", video_id, QUERY, "EpisodeId", "[ID!]", video_id)
    local list = get(data, "queryEpisode")
    local ep = is_list(list) and nonnull(list[1]) or nil
    local info = { id = video_id }
    local descriptor
    if is_dict(ep) then
      local program, channel = get(ep, "program"), get(ep, "channel")
      local function iso(v) if type(v) == "string" then return nonnull(mmrl.parse_iso8601(v)) end end
      info.title = str_only(ep.title)
      info.view_count = nonnull(mmrl.int_or_none(nonnull(ep.view_count)))
      info.duration = nonnull(mmrl.int_or_none(nonnull(ep.duration)))
      local tags = get(ep, "tags")
      if is_list(tags) then
        info.tags = {}
        for _, t in ipairs(tags) do
          local n = str_only(get(t, "name"))
          if n then info.tags[#info.tags + 1] = n end
        end
      end
      info.release_timestamp = iso(ep.started_at)
      info.timestamp = iso(ep.created_at)
      info.series = str_only(get(program, "title"))
      info.series_id = str_only(get(program, "ProgramID"))
      info.channel = str_only(get(channel, "name"))
      info.channel_id = str_only(get(channel, "ChannelID"))
      descriptor = get(channel, "descriptor")
      info.channel_url = fmt("https://telewebion.ir/live/%s", descriptor)
      info.thumbnail = fmt("https://static.telewebion.ir/episodeImages/%s/default", get(ep, "image"))
    end
    -- yt-dlp reads the playlist whatever the reply holds, so a channel with no name for its stream stops here.
    local m3u8_url = fmt("https://cdna.telewebion.ir/%s/episode/" .. video_id .. "/playlist.m3u8", str_only(descriptor))
    if not m3u8_url then mmrl.fail("Failed to obtain m3u8 URL", video_id, { expected = false }) end
    mmrl.report(video_id .. ": Downloading m3u8 information")
    local r = mmrl.fetch(m3u8_url, { require_ok = true, note = "Failed to download m3u8 information", video_id = video_id })
    info.media = mmrl.m3u8_formats(r.body, r.url, { ext = "mp4", id = "hls" }) or {}
    return info
  end,
}
