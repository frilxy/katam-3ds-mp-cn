# Saves

Every console has a list of saves. Whoever hosts picks one of theirs, everybody plays in it, and it is saved there and nowhere else.
Guests write nothing.

Code: `source/savelist.[ch]` (the list and its files), `source/savetrack.[ch]` (when the game has saved, confirmed frames only),
`source/files.[ch]` (writing safely), `../port/core/katam_save.[ch]` (the game's format), `SAVE_DIR` and below in
`source/console/main.c` (what is read and written when). Tests: `test/saves_test.c` (with power cuts at every write and random
histories of several consoles), `test_menu_saves()` in `test/test_main.c`, `test/ui_test.c` (the pages).

## Files

| In `/3ds/katam/` | What |
|---|---|
| `saves/save-NNNN.sav` | one save. The number is never used twice |
| `saves/deleted/` | deleted ones. Moved back up, they are in the list again |
| `saves/taken` | checksums of the games of older versions that are already in the list |
| `single.sav`, `online.sav`, `online-guest.sav` | version 11 and older. Only read, so version 11 goes on working with them |
| `*-kept-N.sav` | version 11 and older. Not read |

A save is a cartridge image of 32,768 bytes with one game, in its first file. The game uses the first 4,752 bytes. At 0x4000
stands what the list says about it: name, order, date, players, where it came from, and a checksum. So a save and its name
are written at once. That part is taken off before the image goes to the game or over the network.

- The list shows the 200 saves played last. Older ones stay on the card and come back when others are deleted.
- The order in the list is a counter. The console's clock only gives the date.
- A new save gets its file when the game first saves, not before: looking into the menu and going back leaves nothing.
- Going to ERASE A FILE in the game empties a save. It stays in the list with 0%, under its name.
- A second or third game inside one file becomes a save of its own the next time the list is read.
- A damaged save stays on the card and can only be deleted.

## In a game

- Single player goes from the list to the page with START GAME (`KatamStartMenu`), without the title screen and the page with
  the three files. Going back from there, erasing and the end of the game lead to the list. `SKIP_FILE_SELECT` in main.c.
- Multiplayer: the host's save is sent to everybody at the start, only to play with. `save_for_session()` first ends the tutorial in it,
  which a session leaves out.
- If the host has gone from an internet game, the others can play on. "No saving without NAME." stays on the screen.
- If the consoles no longer play the same game (desync), nothing is written any more, not even on leaving. The save stays as it was last written.
- If the card is full or locked, the app keeps trying, and asks before it gives up when the game is left.
