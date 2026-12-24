# Third-party notices

OpenGangsters uses the following third-party software.

## SDL3 (version 3.4.12)

The platform layer: window, input, audio. It ships as `SDL3.dll` next to `OpenGangsters.exe`, and the source is
downloaded at configure time from https://github.com/libsdl-org/SDL.

Licence: zlib. Copyright (C) 1997-2026 Sam Lantinga. The full text is in `licenses/SDL3-LICENSE.txt` in the
install folder and in the SDL source.

## GameNetworkingSockets (version 1.6.1)

The connections of a multiplayer match, in the Windows version. Its source is downloaded at configure time from
https://github.com/ValveSoftware/GameNetworkingSockets and linked statically into `OpenGangsters.exe`.

Licence: BSD 3-Clause. Copyright (c) 2018, Valve Corporation. The full text is in
`licenses/GameNetworkingSockets-LICENSE.txt` in the install folder and in `third_party/gamenetworkingsockets/LICENSE`.

## Protocol Buffers (version 3.21.12)

Used by GameNetworkingSockets, downloaded and linked the same way.

Licence: BSD 3-Clause. Copyright 2008 Google Inc. The full text is in `licenses/protobuf-LICENSE.txt` in the install
folder and in `third_party/protobuf/LICENSE`.

## libsmacker

The Smacker (.smk) video decoder, used for the original game's cutscenes. It is vendored in `third_party/libsmacker`
and linked statically into `OpenGangsters.exe`.

Copyright (C) 2012-2020 Greg Kennedy. Licence: GNU Lesser General Public License, version 2.1 or later. The full text is in `third_party/libsmacker/COPYING` and
`licenses/libsmacker-COPYING.txt` in the install folder.

The complete source of OpenGangsters, libsmacker included, is in this repository. Anyone can rebuild `OpenGangsters.exe` against
a modified libsmacker with the build instructions in `README.md`, as section 6 of the LGPL requires.

## dr_mp3

The MP3 decoder for the GOG.com soundtrack files. It is vendored in `third_party/dr_mp3`.

Licence: public domain (Unlicense), or MIT No Attribution at your choice. Copyright 2023 David Reid. See the licence block at the end of
`third_party/dr_mp3/dr_mp3.h`.
