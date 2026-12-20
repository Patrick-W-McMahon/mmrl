-- TED's embedded player (embed.ted.com): yt-dlp's TedEmbedIE sends it on to the talk's page.

return {
  name = "TedEmbed",
  hosts = { "embed.ted.com", "embed-ssl.ted.com" },
  urls = { [[https?://embed(?:-ssl)?\.ted\.com/]] },

  extract = function(url)
    return { type = "url", url = (mmrl.re_sub([[://embed(-ssl)?]], "://www", url)) }
  end,
}
