# OpenGangsters

**Gangsters: Organised Crime, rebuilt for modern Windows.**

OpenGangsters is a reimplementation of *Gangsters: Organised Crime* (Hothouse Creations, 1998), written from scratch in
C++20 on SDL3. Its aim is to play exactly like the original: the same city, the same rules, the same rival gangs, the
same police and F.B.I., now running natively on 64-bit Windows 10 and 11.

> **You need your own copy of the original game.** OpenGangsters ships no game content. It reads the art, sound, music,
> cutscenes and scenarios from an installed copy of *Gangsters: Organised Crime*, either the GOG.com release or the
> original CD version.

## Download

### Windows

Get `OpenGangsters-Setup-1.5.exe` from the [Releases](../../releases) page and run it.

The setup:

1. looks for *Gangsters: Organised Crime* (GOG.com's registry entries, the original game's own registry key, then the
   usual install folders) and fills in the folder for you;
2. checks that the folder really holds the game's files;
3. installs OpenGangsters to Program Files, with Start menu and optional desktop shortcuts.

No Visual C++ redistributable or other runtime is needed.

### Linux (64-bit)

Get `OpenGangsters-1.5-linux-x86_64.tar.gz` from the same page, unpack it anywhere and run `./OpenGangsters`. SDL3 comes
in the archive.

The game folder comes from a Windows install, a Wine prefix, or the GOG.com installer unpacked with `innoextract`.
OpenGangsters looks for it in this order: `$OPENGANGSTERS_GAME_ROOT`; a `Gangsters` folder beside the program or one
level up; `~/.local/share/OpenGangsters/Gangsters`; `~/GOG Games/Gangsters`, `~/Games/Gangsters`,
`~/Games/gog/gangsters-organized-crime` and `~/Gangsters`; then the GOG.com folders inside `$WINEPREFIX` or `~/.wine`.
You can also start it with `--game-root <folder>`. Saves and settings go to `~/.local/share/OpenGangsters` (or
`$XDG_DATA_HOME/OpenGangsters`).

## Features

- **The original game, faithfully rebuilt.** The simulation, the management book, the street view and the menus follow
  the original game's behaviour, checked against the 1998 release.
- **Multiplayer (Windows).** Two to four players in one city, with computer gangs in the empty seats. See
  [Multiplayer](#multiplayer).
- **Runs natively on 64-bit Windows.** No compatibility modes, no virtual machine, no 256-colour desktop tricks.
- **Modern display sizes.** Windowed or borderless fullscreen, from 640x480 up to 3840x2160.
- **Your saves are safe.** Saves, settings and the Hall of Fame live in `%APPDATA%\OpenGangsters`, so they survive
  reinstalls and upgrades; uninstalling asks before deleting them. The original game's folder is only read, never
  written to.
- **The original manual on F9.** Press F9 in the game to open the original manual (`Manual.pdf`, included with the
  GOG.com release) from your game folder in your PDF viewer.
- **Data mods.** Plain-text data files in the game's `Data` folder (for example `Constants.txt`) are read before the
  shipped `.xtx` files, as the original game does.
- **Cutscenes and soundtrack.** The original Smacker videos and the GOG.com soundtrack play as they did.
- **Tested.** More than 3,500 automated tests check the rules of the game.

## Multiplayer

On Windows. Two to four people play one city, and the computer runs the empty seats. One player's PC hosts: there is no
server to rent, and Steam is not needed. Everybody needs the same version of OpenGangsters and unchanged files of the
original game.

**Host:** *Multiplayer*, then *Host Game*. Choose the city, the goal and a password if you want one, and press *Start
Game* when everyone is ready. Windows may ask whether the game may use the network. Allow it, or nobody can join.

**Join:**

- In the same house, the game appears by itself on the Multiplayer page.
- Over the internet, open *Internet Games* and pick a game, or enter the host's invite code.
- By address, type the host's address. Over the internet, the host must first open UDP port 31998 on his router.

If an internet game cannot be reached, a router is in the way. Mobile networks and some companies' and schools' networks
do this. Let another player host, or join by address.

**During the match** everyone plans at the same time, and the week starts when all have pressed *Begin the Working Week*
or the planning time is over. F12 writes to all, F9 to F11 to one player, Ctrl+Q opens the box for leaving. Go Straight
and Run for Office are not available.

**When something breaks:** a player who loses his connection has two minutes to get back, and his game tries by itself.
Every player's game saves the match each week, so if the host is gone, any player can open it again under *Saved
Matches*.

**Privacy.** Nothing is sent until you open the Multiplayer page.

- Players connected to each other can see each other's IP address. The connection is encrypted, but a name proves
  nothing: play with people you trust.
- *Internet Games* uses our lobby, a Supabase project. While a game is open it keeps the game's name, city, version,
  planning time and number of players. To connect two players it passes on their network addresses and deletes them soon
  after. A public STUN server (Cloudflare or Google) tells each PC its own address.
- A password is checked by the host's PC. It is never sent to the lobby or saved.

## Update check

*Check for Updates* on the main menu asks GitHub whether there is a newer version. Nothing is sent until you press it.

Each press sends one request to `api.github.com`, asking for the latest OpenGangsters release. The request carries the
game's version (`User-Agent: OpenGangsters/1.5`) and nothing else: no ID, no statistics, no cookies. Like any web
request, it shows GitHub your IP address. If a newer version is out, a line on the main menu says so; click it to open
the release page in your browser. The game never downloads or installs anything itself.

The game can also check by itself, at most once a day. That is off unless you turn it on, or said yes in an earlier
version. To change it, click the version number at the top left of the main menu, or set `UpdateCheck=1` (on) or
`UpdateCheck=0` (off) in `settings.ini` (in `%APPDATA%\OpenGangsters` on Windows, `~/.local/share/OpenGangsters`
on Linux). On Linux the check uses the system's libcurl when it is installed; without it, nothing is sent.

## Not included

- **Multiplayer on Linux.** The Multiplayer Game button is on the main menu but disabled there. Single-player campaigns,
  scenarios and the tutorials all work.

## Upgrading from OpenGOC

OpenGangsters was called OpenGOC before version 1.0. The new setup upgrades an OpenGOC install in place, removing the old
program, shortcuts and registry entry. The first time OpenGangsters runs, it moves your saves, settings and Hall of Fame
from `%APPDATA%\OpenGOC` to `%APPDATA%\OpenGangsters`.

## Troubleshooting

**The setup can't find my game.** Click *Browse* and pick the folder the game is installed in (the one with the
`Graphics` folder inside it). The setup checks for `Graphics\game.pal`, `locations.tyl` and `locations.dat`.

**I want to use a different copy of the game.** Run the setup again, or edit `installed.ini` in the OpenGangsters install
folder and change the `GameRoot=` line.

**Where are my saves?** Press Win+R and type `%APPDATA%\OpenGangsters`.

**A game won't start (LOAD FAILED).** The red banner names the data file that could not be read. `log.txt` in the
saves folder (`%APPDATA%\OpenGangsters` on Windows, `~/.local/share/OpenGangsters` on Linux) has the details: the file
names tried and why each failed. The previous run's log is kept as `log.old.txt`. Include it when you report a problem.

**F9 says there is no Manual.pdf.** The manual comes with the GOG.com release of the original game. Put `Manual.pdf` in
the game folder (the one with the `Graphics` folder inside it).

## Building from source

Requirements: Visual Studio 2022 or later with *Desktop development with C++* (it includes CMake). The first configure
downloads SDL3 3.4.12, GameNetworkingSockets 1.6.1 and protobuf 3.21.12 and checks each against a SHA-256 hash.

```
cmake -S . -B build -A x64
cmake --build build --config RelWithDebInfo --parallel
```

- The game is `build\bin\RelWithDebInfo\OpenGangsters.exe`.
- Run from a build tree, it uses the stock GOG.com folder or the folder named in the registry. Pass
  `--game-root <folder>` to use another copy.
- Saves and `settings.ini` go to the folder it is started from.

**Tests:** `build\bin\RelWithDebInfo\goc_tests.exe` (`--filter <text>` runs a subset). Tests that need the original game
files look for them at the `GOC_GAME_ROOT` CMake cache path, and pass without running when the files are not there.

`-DGOC_FETCH_SDL=OFF` with no SDL3 installed builds a headless variant that opens no window (used for tooling).

`-DGOC_MULTIPLAYER=OFF` builds without multiplayer and without its two libraries. The Linux package is built this way.

### Building the setup program

This also needs Inno Setup 6.

```
powershell -ExecutionPolicy Bypass -File installer\build_installer.ps1
```

The script:

1. makes a Release build with the MSVC runtime linked statically (`-DGOC_STATIC_CRT=ON`), so players need no
   Visual C++ redistributable, and with no console window (`-DGOC_GUI_SUBSYSTEM=ON`; started from a terminal, the
   game still prints to it);
2. checks the binaries for runtime DLL dependencies and that the game opens no console;
3. stages the files and writes `dist\OpenGangsters-Setup-<version>.exe`.

The wizard's pictures are `installer/images/*.bmp`, made from `installer/sidepanel.jpg` and `installer/cornerimage.jpg`
by `python installer/make_wizard_images.py` (needs Pillow). Re-run it after changing either picture. The setup and
shortcut icon `installer/icon.ico` is made from `installer/icon.jpg` by `python installer/make_icon.py`.

## Source layout

| Folder | Contents |
|---|---|
| `src/data` | Decoders for the original data formats and tables |
| `src/core` | The simulation: city, economy, orders, combat, police, AI |
| `src/assets` | Loaders for palettes, tiles, sprites, heads and sounds |
| `src/present` | The isometric, rooftop and city-plan views |
| `src/platform` | The SDL3 window, input and audio, and the file system over the original install |
| `src/game` | The application: menus, the management book, the street screen, saves |
| `tests` | The test suite |
| `third_party` | Vendored libsmacker (Smacker video) and dr_mp3 |
| `installer` | The Inno Setup script and its build script |

## Credits and licences

OpenGangsters by KeenAsGreen.

OpenGangsters uses SDL3 (zlib licence), GameNetworkingSockets and protobuf (BSD licence), libsmacker (LGPL 2.1 or later)
and dr_mp3 (public domain). See
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

*Gangsters: Organised Crime* was made by Hothouse Creations and published by Eidos Interactive in 1998. The game and its
content belong to their respective owners. OpenGangsters is a fan project, not affiliated with or endorsed by them. You
need your own copy of the game to play.
