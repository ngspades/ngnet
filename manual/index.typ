// The landing page (HTML only)
#import "/template.typ": *
#import "/chapters.typ": chapters
#chapter-page("index", "ngnet manual")[
  The documentation of *ngnet*, the network layer of Nexgen Spades in C: ENet for native players, WebRTC DataChannels for browsers, rooms by join code, and the client of the master server (the server list only — it carries no signalling; a browser joins a listed server by WebRTC direct from its row). It carries bytes and knows no game: any Ace of Spades style server or client can use it, a server such as LSD or SpadesX with a handful of changed lines (the ENet shim), a new game through the native API.

  #html.elem("div", attrs: (class: "cards"))[
    #for c in chapters {
      html.elem("a", attrs: (class: "card", href: c.file + ".html"))[
        #html.elem("b")[#c.part]
        #c.title
      ]
    }
  ]

  == The organization and its repositories

  #wide-table(
    (auto, 1fr),
    table.header([*Where*], [*What*]),
    [#link(u-org)[github.com/ngspades]], [The organization: every repository below.],
    [#link(u-site)[ngspades.obex.pw]], [Nexgen Spades, the game: news, the server list and the browser game.],
    [#link(u-server)[ngspades-server]], [The game server that uses ngnet (WebRTC browsers, the master client, rooms) — its #link(u-server-manual)[manual] is the operator's view of this library.],
    [#link(u-client)[shoot-and-destroy-c-client]], [The game client: joins by ENet, by WebRTC direct and by room code, through this library's client side.],
    [#link(u-protocol)[ngspades.github.io/protocol]], [The protocol documentation: what the bytes ngnet carries mean (0.75 and 1.0, the master, the ping formats).],
    [#link(u-master)[master-server]], [The public list this library announces to and reads.],
    [#link(u-atyha)[ngspades.github.io/atyha]], [Atyha: the rooms-by-code signalling (`deps/atyha` here; #link(u-atyha-repo)[source]).],
    [#link(u-maps)[maps]], [The maps the servers play (the list rows this library reads name them).],
    [#link(u-plugins)[plugins]], [Lua plugins for the game server.],
    [#link(u-sadctl)[sadctl]], [Runs several server instances on one machine.],
  )

  #html.elem("div", attrs: (class: "pdfs"))[
    Offline: #link("ngnet-manual.pdf")[the full manual as one PDF]. Source: #link("https://github.com/ngspades/ngnet")[github.com/ngspades/ngnet], this manual in its #repo("manual/")[`manual/` folder]. The notes behind chapters 7 to 9 are #repo("docs/master.md"), #repo("docs/wire.md") and #repo("docs/porting.md") in the repository.
  ]
]
