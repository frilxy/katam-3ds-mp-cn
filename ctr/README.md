# Kirby & the Amazing Mirror, Multiplayer Port: how to play

This is an unofficial fan project. It contains no game data: you need your own copy of the game.

## What you need

- A New Nintendo 3DS, New 3DS XL or New 2DS XL. Older models are too slow.
- A recent version of Luma3DS, with its plugin loader **off**: hold L + D-Pad Down and press SELECT,
  and look for "Plugin Loader" in the menu that opens.
- Your own dump of the **USA** version of the game.
- For sound, the file `/3ds/dspfirm.cdc`. You may already have it. If the app says that sound is off:
  open the same Luma menu, choose **Miscellaneous options**, then **Dump DSP firmware**, and start the
  app again.

## Install

1. Copy the game dump to the SD card, with exactly this folder and name:

       /3ds/katam/katam.gba

2. Copy `katam.cia` to the SD card and install it with FBI.
3. Start it from the HOME Menu. If the game file is missing or wrong, the app says so.

A newer `.cia` installs over the old one. Your saves and settings stay.

**Speed test** in Settings takes up to 90 seconds and says how fast the console runs the game. The result is
also in `/3ds/katam/speedtest.txt`.

## Play

**Single Player** starts the game. It saves by itself at the usual moments, for example when you enter a
new room. To go back to the menu, open the log with ZL + ZR + START + SELECT and touch **Leave game**.

**Multiplayer** is for 2 to 4 consoles over the internet or your own network. It needs a server: one person runs it on a computer, see
`server/README.md`.

**Saves.** Multiplayer never writes to your single player save. The first player in the lobby chooses which game is
played, and the app has already picked the likely one: the multiplayer game you played before, or, the first time, a copy of the
single player file that got furthest. The progress is saved on every console, so any of you can be the first player next time.

To go on alone with a multiplayer game, choose **Settings**, **Copy save**, then one of your three files. The save as it
was before stays on the SD card as `single-kept-1.sav`, `-2` and so on. To use one again, rename it to `single.sav`.
Multiplayer games that make room for another one stay too, as `online-kept-1.sav` and so on.

The menus work with the buttons and by touch. Their pictures, music and sounds come from your ROM.

1. Choose **Multiplayer**, then **Enter address**, and type what the host gives you. It looks like
   `203.0.113.5`, sometimes with a port: `203.0.113.5:27885`. The app remembers it.
2. Choose **Connect**. The first time, it asks for a nametag of 1 to 12 letters.
3. When everyone is in the lobby, the first player chooses the game, if it is not the right one already, and presses START.

Everyone needs the same version of this app.
During an online game HOME and sleep mode are off, so use **Leave game** in the log to stop. If somebody leaves,
the computer plays that Kirby.

## Buttons

The game's buttons are the same as on the Game Boy Advance. The Circle Pad works like the D-Pad.

The bottom screen shows a live map. A hopping frame marks your room and arrows show its exits: white if you
have been there, orange if not.

| Touch | |
|---|---|
| drag | moves the map |
| a room | tells you about it |
| a name, or your Kirby's head | goes back to you; it also does so by itself after a while |
| L and R signs | other areas |
| WORLD, ZOOM | the whole world, or a smaller scale |


| Buttons | |
|---|---|
| X | picture: Wide, Classic 1.5x or Classic 1x |
| ZL + ZR + START + SELECT | switches the bottom screen between the map and the log |

**Wide** fills the whole screen at the original pixel size, in every room and menu, so you see more of the level.

The log also has the buttons **Report problem** and **Leave game**. Drag it to scroll back; **To live**
returns to the newest line.

**L + D-Pad Down + SELECT belongs to Luma3DS.** It opens Luma's own menu and stops the game while the
menu is open. All three are also buttons of the game, so avoid that combination, above all online.

## When something goes wrong

1. Soon after it happened, press ZL + ZR + START + SELECT and touch **Report problem**. The button shows
   "Saved" when it is done. Press the same buttons to get the map back, and go on playing.
2. After a crash or a freeze there is nothing to touch: a report is saved by itself.
3. The reports are on the SD card in `/3ds/katam/diag/`. Send the `.kdg` file with the highest number.

A report holds your button presses, your save, timings and pictures of both screens. It holds no names or
network addresses. Do not send `link.key` from that folder.

**Debug link** in Settings sends the logs and reports to a computer in your own network. It is for testing and
off at first. Start `python3 tools/devlink.py pair` on the computer, switch the link on, and compare the number
on both screens: A if it is the same, B if not. The computer can only read logs, not change the console.

If a red notice says that the game is not saved, the SD card is full or locked. The app keeps trying.

The logs always leave 8 MB of the SD card free for saves. On a card that is nearly full, logging stops and
problem reports fail.
