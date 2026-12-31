# Kirby & the Amazing Mirror for Nintendo 3DS: how to play

This is an unofficial fan project. The game is not included: you need your own copy.

## What you need

- Any console of the 3DS family. A New Nintendo 3DS, New 3DS XL or New 2DS XL has the smoothest picture. On an older one
  (3DS, 3DS XL, 2DS) the game runs at the same speed, but online it leaves out single pictures when another player's
  buttons arrive late.
- A recent version of Luma3DS, with its plugin loader **off**: hold L + D-Pad Down and press SELECT,
  and look for "Plugin Loader" in the menu that opens.
- Your own dump of the **USA** version of the game.
- For sound, the file `/3ds/dspfirm.cdc`. You may already have it. If the app says that sound is off:
  open the same Luma menu, choose **Miscellaneous options**, then **Dump DSP firmware**, and start the
  app again.

## Install

1. Copy the game dump to the SD card, with exactly this folder and name:

       /3ds/katam/katam.gba

2. Copy `katam.cia` to the SD card and install it with FBI. Or copy the `.3dsx` to `/3ds` and start it from the Homebrew Launcher.
3. Start it from the HOME Menu. If the game file is missing or wrong, the app says so.

A newer `.cia` installs over the old one. Your saves and settings stay.

**Speed test** in Settings takes up to two minutes and says how fast the console runs the game. The result is
also in `/3ds/katam/speedtest.txt`, on an older 3DS in `speedtest-old3ds.txt`. If you hold L while choosing it on a New one, it
runs as slowly as an older one and writes `speedtest-old.txt`.

## Play

**Single Player** shows your saves. Pick one, or **New save**. The game saves by itself at the usual moments, for example
when you enter a new room. To go back to your saves, touch the door on the map or press B in the game's own menu.

**Multiplayer** is for 2 to 4 consoles, old and new ones together:

- **Internet** is for players anywhere. It needs a server: one person runs it on a computer, see `server/README.md`.
- **Local play** is for consoles in the same room, by local wireless. It needs no server and no internet.

**Saves.** Every console has its own list of saves, and each one can be played alone or with others. In multiplayer the host
picks one of theirs. The game is saved there, and nowhere else.

Press X on a save to rename, copy or delete it. A deleted save is moved to `/3ds/katam/saves/deleted` on the SD card. To get it
back, move the file up into `/3ds/katam/saves`.

Saves from version 11 and older show up in the list by themselves, for example as "File 1" or "Hosted game". The old files stay as they were.

The menus work with the buttons and by touch. Their pictures, music and sounds come from your ROM.

Over the internet:

1. Choose **Multiplayer**, **Internet**, then **Enter address**, and type what the host gives you. It looks like
   `203.0.113.5`, sometimes with a port: `203.0.113.5:27885`. The app remembers it.
2. Choose **Join**. The first time, it asks for a nametag of 1 to 12 letters.
3. When everyone is in the lobby, the first player picks a save and presses START.

In the same room:

1. One of you chooses **Multiplayer**, **Local play**, **Host a game** and picks a save.
2. The others choose **Join a game** and then the name of the host. A grey name can't be joined: that game is full or has started, or your versions or ROMs differ.
3. The host presses START. If the host leaves, the game ends for everybody.

In the lobby, SELECT opens the Collection Room of the save that was picked. A spray paint you choose there is your Kirby's colour
in the game, until you close the app.

Everyone needs the same version of this app and the same ROM.
There is no HOME Menu and no sleep mode in multiplayer, from the lobby on. Touch the door on the map to leave. If somebody leaves or drops out,
the CPU takes over that Kirby, and its name changes to "CPU". If that was the player whose save it is, you can play on over the internet, but nothing is saved from then on.

## Buttons

The game's buttons are the same as on the Game Boy Advance. The Circle Pad works like the D-Pad.

**Settings**, **Buttons** changes them: choose what you want to do, then press the button for it. If that button was already taken, the
two swap. The Circle Pad always walks, and the app's own menus keep their buttons.

The bottom screen shows a live map; before the first area there is only the door, at the lower right. A hopping frame marks your room and arrows show its exits: white if you
have been there, orange if not.

| Touch | |
|---|---|
| drag | moves the map |
| a room | tells you about it |
| a name, or your Kirby's head | goes back to you; it also does so by itself after a while |
| the triangles at the top | other areas |
| the door | leaves the game, after a question |
| WORLD, ZOOM | the whole world, or a smaller scale |

The picture fills the whole screen at the original pixel size, in every room and menu, so you see more of the level.
**Settings**, **Picture** also has the two classic ones, 1.5x and 1x.

**L + D-Pad Down + SELECT belongs to Luma3DS.** It opens Luma's own menu and stops the game while the
menu is open. All three are also buttons of the game, so avoid that combination, above all online.

## When something goes wrong

1. Soon after it happened, press ZL + ZR + START + SELECT (older 3DS: L + R + START + SELECT). The log takes the place of the
   map. Touch **Report problem**; the button shows "Saved" when it is done. Press the same buttons to get the map back, and go
   on playing. Drag the log to scroll back; **To live** returns to the newest line.
2. After a crash or a freeze there is nothing to touch: a report is saved by itself.
3. The reports are on the SD card in `/3ds/katam/diag/`. Send the `.kdg` file with the highest number.

A report holds your button presses, your save, timings and pictures of both screens. The pictures show the
nametags of all players, and after a crash in a menu whatever was on the screen, such as the server's address.
Apart from the pictures it holds no names or network addresses. Do not send `link.key` from that folder.

**Debug link** in Settings sends the logs and reports to a computer in your own network. It is for testing and
off at first. Start `python3 tools/devlink.py pair` on the computer, switch the link on, and compare the number
on both screens: A if it is the same, B if not. The computer can only read logs, not change the console. While it is on, a
New 3DS plays as slowly as an older one if you hold L while choosing a game. **Wireless test**, on the same page, measures
local wireless between two consoles. The debug link pauses during local play.

If a red notice says "Can't save", the SD card is full, locked or missing. The app keeps trying.

The logs always leave 8 MB of the SD card free for saves. On a card that is nearly full, logging stops and
problem reports fail.
