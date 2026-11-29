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
  #text(fill: muted)[https:\/\/ngspades.github.io/ngnet/]
]
#pagebreak()
#outline(depth: 2, indent: 1em)
#set heading(numbering: "1.1")
#show: body => paged-page("Manual", body)
#for c in chapters {
  heading(level: 1)[#c.title]
  include "/chapters/" + c.file + ".typ"
}
