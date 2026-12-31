<div align="center">

https://github.com/user-attachments/assets/1fd3ca76-80b9-451e-ac6d-df53c7aca279

</div>

## AI Disclaimer

This software is built by iterating with Claude Code. I did not write a single line of code.

## Built on the katam decompilation

All of the game's logic comes from **[jiangzhengwenjz/katam](https://github.com/jiangzhengwenjz/katam)**, the
decompilation of *Kirby & The Amazing Mirror* by jiang and its contributors. Without their work this port would
not exist. Their repository is part of this one, with its whole history, in [`decomp/`](decomp/).

It started from **[katam-port](https://github.com/sh1ftmaker/katam-port)** by sh1ftmaker, which runs the
decompilation on a PC and in a browser. It is in [`katam-port/`](katam-port/), also with its history.

## What is Amazing Mirror 3DS?

A native port of *Kirby & The Amazing Mirror* (Game Boy Advance, USA) for the Nintendo 3DS, with online co-op
for 2 to 4 players. It is not an emulator. Every console runs the whole game, and only button presses travel
over the network.

**Work in progress.** Download the [latest release](https://github.com/nyannurs/katam-3ds-mp/releases/latest).

**Discord:** find people to play with, or leave a suggestion, at [discord.gg/RMhdr37mXd](https://discord.gg/RMhdr37mXd).

## Features

- **Online co-op**: 2 to 4 players over the internet, through a small server that one of you runs.
- **Local play**: consoles in the same room play by local wireless, without a server or internet.
- **Rollback netcode**: your own Kirby reacts as fast as offline, however far away the others are.
- **Wide view**: 400x240 at the original pixel size instead of 240x160, so you see more of every room. The
  classic picture is a setting.
- **Live map** on the touch screen that shows where everybody is.
- **Nametags and spray paints**: every Kirby carries its player's name, in the colour picked in the Collection Room.
- **Buttons**: every button of the game can be changed in the settings.
- **Saves**: every console has a list of saves. The host picks one and everyone plays in it.
- **60 frames per second**, also where the original slows down. Apart from that it plays like the original,
  and is tested against it frame by frame.
- **Old and New 3DS** play together, at full speed on every model. Online, an older model sometimes skips a
  picture; a New 3DS stays smooth.

## Setup

You need a 3DS with Luma3DS and your own dump of the **USA** version of the game.

1. Check your dump. Its SHA-1 is `274b102b6d940f46861a92b4e65f89a51815c12c`.
2. Copy it to the SD card as `/3ds/katam/katam.gba`.
3. Install the `.cia` from the [latest release](https://github.com/nyannurs/katam-3ds-mp/releases/latest) with FBI:
   scan the QR code there with **Remote Install**, or copy the file to the SD card. A `.3dsx` for the Homebrew Launcher
   is attached there, too.
4. Start it from the HOME Menu. If the ROM is missing or a different one, the app says so.

Sound, menus, buttons and multiplayer: [ctr/README.md](ctr/README.md).

## Hosting a server

Play over the internet needs a server that one of you runs on a computer. Local play needs none.

1. Run `python3 katam_server.py` from [`server/`](server/). It needs Python 3.8 or newer and nothing else.
2. Forward **UDP port 27885** on the host's router to that computer. The other players forward nothing.
3. Give the others your public IP address. They type it on the 3DS under **Multiplayer**, **Internet**.

If the host cannot forward a port, `katam_direct.py` connects two homes without it. Every step, also for
Linux and rented servers: [server/README.md](server/README.md).

## Game data

The game is not included. The app reads its graphics, music and sounds from your own copy.
[`decomp/`](decomp/) and [`katam-port/`](katam-port/) are those projects as their authors publish them.

## For developers

| Folder | Contents |
|---|---|
| [`decomp/`](decomp/README.md) | the katam decompilation, with its history |
| [`katam-port/`](katam-port/README.md) | katam-port, with its history and this port's changes |
| [`ctr/`](ctr/README.md) | the 3DS app: menus, lobby, touch map, video, sound, saves |
| [`port/`](port/ctr/README.md) | the game on the 3DS: core, renderer, wide view, diagnostics |
| [`net/`](net/README.md) | client, session and rollback code |
| [`server/`](server/README.md) | relay server in Python 3, no dependencies |
| [`docs/`](docs/) | [how the parts fit together](docs/ARCHITECTURE.md), [building](docs/BUILDING.md), network protocol, diagnostics, third-party sources |
| `probe/`, `tools/` | hardware tests, build and debugging tools, [checks before a release](tools/release/README.md) |

## Credits

- [katam](https://github.com/jiangzhengwenjz/katam) by jiangzhengwenjz and contributors: the decompilation this
  port is built on.
- [katam-port](https://github.com/sh1ftmaker/katam-port) by sh1ftmaker: the PC and browser port of the
  decompilation that this one started from.
- [curl](https://curl.se/), [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) and [zlib](https://zlib.net/): the app
  asks GitHub with them whether a newer version is out.
- [devkitPro](https://devkitpro.org/) and libctru, [makerom](https://github.com/3DSGuy/Project_CTR),
  [bannertool](https://github.com/carstene1ns/3ds-bannertool) and [Azahar](https://github.com/azahar-emu/azahar)
  for building and testing.
- [pycgfx](https://github.com/skyfloogle/pycgfx) by skyfloogle (MIT): the file format of the HOME Menu banner
  model follows it.

Unofficial fan project, not affiliated with or endorsed by Nintendo or HAL Laboratory.
