// The chapters, in reading order. `file` is chapters/<file>.typ, also the
// HTML page's name; `part` groups them in the navigation. The chapters are
// written here; ../README.md and ../docs/ are the repository's shorter notes
// behind them, linked from the chapters that draw on them.
#let chapters = (
  (file: "01-overview", title: "What ngnet is", part: "Using ngnet"),
  (file: "02-shim", title: "The ENet shim", part: "Using ngnet"),
  (file: "03-configuration", title: "Configuration", part: "Using ngnet"),
  (file: "04-native-api", title: "The native API and the client", part: "Using ngnet"),
  (file: "05-build", title: "Building and linking", part: "Using ngnet"),
  (file: "06-lsd", title: "Example: LSD", part: "Using ngnet"),
  (file: "07-master", title: "The master server", part: "Reference"),
  (file: "08-wire", title: "The browser wire", part: "Reference"),
  (file: "09-porting", title: "Porting the game's server and client", part: "Reference"),
  (file: "10-layout-tests", title: "Layout and tests", part: "Reference"),
)
