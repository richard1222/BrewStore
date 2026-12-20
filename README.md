# BrewStore

BrewStore v1.02 — by Richard (Saber)

## What it is

BrewStore puts the Brewology PS3 store on the PS3 itself. Browse the
store, read about an app, and download its PKG straight to
/dev_hdd0/packages — no PC, no browser, no USB stick. When a download
finishes, install it with the XMB Package Manager like any other PKG.
BrewStore never installs or deletes anything itself; it only downloads.

## How it works

- Home screen: Newest, Apps, Games, Emulators, Dev, multiMan Themes,
  multiMan Plugins, Search, and a "By Richard (Saber)" shortcut that
  lists everything by the author.
- Lists show name, version, author, category and date, 8 at a time.
  Left/Right flips pages; the store is read live from
  store.brewology.com every time, so what you see is what is on the
  site right now — nothing is cached or mirrored.
- Search uses the on-screen keyboard and the store's own search, so
  results match the website.
- The detail page shows the app's full description from the store,
  its version, author, date, file size and the start of its SHA-256.
- Downloads show a live progress bar with percent and bytes, and
  Circle cancels. A cancelled or interrupted download keeps its .part
  file and RESUMES next time instead of starting over — and the
  resume is checked, so a server that answers a resume request wrong
  can never corrupt the file.
- Every finished download is verified against the SHA-256 the store
  itself publishes for that file. If the hash does not match, the
  file is deleted and you are told — a bad download never reaches
  your packages folder.
- Hold START+SELECT for 1.5 seconds to exit from anywhere.

## Why it's better

The usual way to get homebrew is: find it on a PC browser, download
it, copy it to USB or FTP it over, then install. BrewStore cuts that
down to: pick it, download it, install it. Because it reads the live
store, new releases and updates show up the moment they are published
— including updates to the other Saber apps. And because every PKG
is hash-checked against Brewology's own published SHA-256, what
lands in /dev_hdd0/packages is provably the exact file the store
serves.

## Notes

- Needs an internet connection. Downloads are capped at 1 GiB.
- Free space on /dev_hdd0 is shown on the detail page as a guide.
- Runs on CFW and HEN. Title ID STOR00001.

## Building

PSL1GHT toolchain (WSL distro CodexPS3Build): `make pkg` in this
tree produces the installable PKG. Host-side parser tests live in
`tests/`.

## Community

- Discord server: https://discord.gg/kxjXMva2NG
- Discord: unosdoppleganger
