-- Test adapter for the manifest helpers. Each path picks a case.
local ISM = [[<?xml version="1.0"?>
<SmoothStreamingMedia MajorVersion="2" MinorVersion="0" TimeScale="10000000" Duration="40000000">
 <StreamIndex Type="video" Name="video" Chunks="2" QualityLevels="1" Url="QualityLevels({bitrate})/Fragments(video={start time})">
  <QualityLevel Index="0" Bitrate="1000000" FourCC="H264" MaxWidth="1280" MaxHeight="720" CodecPrivateData="000000016742E01E"/>
  <c t="0" d="20000000"/>
  <c d="20000000"/>
 </StreamIndex>
</SmoothStreamingMedia>]]

return {
  name = "manifests",
  hosts = { "stream.example" },
  extract = function(url)
    local case = url:match("^https://stream%.example/(.*)$")
    if case == "ism" then
      local media = mmrl.ism_formats(ISM, "https://stream.example/v.ism/Manifest", { id = "mss" })
      return { title = "ISM", media = media }
    elseif case == "list" then
      return { title = "List", media = {
        { kind = "video", url = "https://stream.example/a.mpd", protocol = "dash",
          fragment_base_url = "https://stream.example/seg/",
          fragments = { { path = "init.mp4" }, { path = "1.m4s", duration = 2 }, { url = "https://cdn.stream.example/2.m4s", duration = 2 } } },
      } }
    elseif case == "bad-token" then
      return { media = { { kind = "video", url = "https://stream.example/a.mpd", protocol = "dash", fragments = "mmrl-fragments:99" } } }
    elseif case == "bad-ism" then
      return { media = { { kind = "video", url = "https://stream.example/a", protocol = "ism" } } }
    elseif case == "bad-path" then
      return { media = { { kind = "video", url = "https://stream.example/a.mpd", protocol = "dash", fragments = { { path = "1.m4s" } } } } }
    elseif case == "live" then
      -- A live DASH manifest; mmrl_config.ignore_dynamic_mpd leaves out its format.
      local media = mmrl.mpd_formats([[<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="dynamic"><Period><AdaptationSet mimeType="video/mp4">
        <Representation id="v" bandwidth="800000" width="640" height="360"><BaseURL>v.mp4</BaseURL></Representation>
        </AdaptationSet></Period></MPD>]], "https://stream.example/live.mpd")
      return { title = "Live " .. #media, media = media }
    elseif case == "parse-error" then
      local media, err = mmrl.mpd_formats("<not xml", "https://stream.example/a.mpd")
      if media == nil and type(err) == "string" then return nil end
      error("expected a parse error")
    end
    return nil
  end,
}
