// The whole manual as one PDF
#import "/template.typ": *
#import "/chapters.typ": chapters
#set document(title: "ngnet manual")
#set page(paper: "a4", margin: 2cm)
#align(center + horizon)[
  #text(size: 30pt, weight: "bold", fill: accent)[ngnet]
  #v(0.3em)
  #text(size: 20pt)[ENet and WebRTC for Ace of Spades style games]
  #v(2em)
  #text(fill: muted)[#link(u-manual)[ngspades.github.io/ngnet]]
  #v(1em)
  #text(size: 11pt)[Source: #link("https://github.com/ngspades/ngnet")[github.com/ngspades/ngnet]]
]
#pagebreak()
#outline(depth: 2, indent: 1em)
#v(1em)
#block(width: 100%, inset: 8pt, stroke: 0.4pt + rgb("#cfc8bd"))[
  *Elsewhere in the ngspades organization* (#link(u-org)[github.com/ngspades]):
  #link(u-site)[Nexgen Spades, the game] ·
  #link(u-server-manual)[the server manual] ·
  #link(u-protocol)[protocol documentation] ·
  #link(u-master)[master server] ·
  #link(u-atyha)[Atyha] ·
  #link(u-client)[the client]
]
#pagebreak()
#set heading(numbering: "1.1")
#show: body => paged-page("Manual", body)
#for c in chapters {
  heading(level: 1)[#c.title]
  include "/chapters/" + c.file + ".typ"
}
