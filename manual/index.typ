// The landing page (HTML only)
#import "/template.typ": *
#import "/chapters.typ": chapters
#chapter-page("index", "ngnet manual")[
  The documentation of *ngnet*, the network layer of Nexgen Spades in C: ENet for native players, WebRTC DataChannels for browsers, and the client of the master server (the server list and the WebRTC signalling). It carries bytes and knows no game: any Ace of Spades style server or client can use it, a server such as LSD or SpadesX with a handful of changed lines (the ENet shim), a new game through the native API.

  #html.elem("div", attrs: (class: "cards"))[
    #for c in chapters {
      html.elem("a", attrs: (class: "card", href: c.file + ".html"))[
        #html.elem("b")[#c.part]
        #c.title
      ]
    }
  ]

  #html.elem("div", attrs: (class: "pdfs"))[
    Offline: #link("ngnet-manual.pdf")[the full manual as one PDF]. Source: #link("https://github.com/ngspades/ngnet")[github.com/ngspades/ngnet], this manual in its `manual/` folder (it is made from the repository's `README.md` and `docs/`). The game server that uses it: #link("https://ngspades.github.io/server/")[ngspades.github.io/server]; the protocol: #link("https://ngspades.github.io/protocol/")[ngspades.github.io/protocol].
  ]
]
