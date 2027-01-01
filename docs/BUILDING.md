# Building it yourself

Nobody needs this to play: the [latest release](https://github.com/nyannurs/katam-3ds-mp/releases/latest) is ready to install.

These steps come from the Mac on which the releases are made. They have not been tried from a fresh clone, on Linux or on
Windows. If one is wrong or missing, please open an issue.

**A build of your own can't play with a release.** Everybody in a game needs the same build, see "The app's identity" in
[ARCHITECTURE.md](ARCHITECTURE.md). Single player works.

## What you need

| | Version used here |
|---|---|
| your own dump of the USA ROM, SHA-1 `274b102b6d940f46861a92b4e65f89a51815c12c` | |
| [devkitPro](https://devkitpro.org/wiki/Getting_Started) with `3ds-dev`, `gba-dev`, `3ds-curl`, `3ds-mbedtls` and `3ds-zlib` | devkitARM 16.1.0, libctru 2.7.1, citro2d 1.7.0, citro3d 1.7.1 |
| Emscripten | 7.0.0 |
| Node.js | 26 |
| Python | 3.15 |
| ffmpeg, for the HOME Menu banner | |
| clang and make, on a Mac from the Xcode Command Line Tools | |
| agbcc, makerom and bannertool | see [THIRD_PARTY.md](THIRD_PARTY.md) |

makerom goes to `third_party/makerom/makerom`, bannertool to `third_party/bannertool/bannertool`. Some build files expect a
Mac: they use `lockf`, `shasum` and the clang of the Command Line Tools.

## Without the ROM

The app with a test pattern in place of the game, and the tests of the network, the server, the menus and the logs:

```
make -C ctr
make -C ctr hosttest nettest
make -C net test
python3 -m unittest discover -s server/tests
make -C port/diag test
```

## The game

1. Put the ROM at `rom/katam.gba` and link it: `ln -s ../rom/katam.gba decomp/baserom.gba`.
2. Install agbcc into `decomp/` with its own `install.sh`, see [decomp/INSTALL.md](../decomp/INSTALL.md). Then `make -C decomp`.
3. `port/setup.sh` makes the sources that other machines can compile, in `build/web`.
4. `port/core/tools/build.sh` builds the game for node. `make -C port/core/tests` tests it.
5. `make -C port/ppu -f Makefile -f test/around.mk around-table` makes the table of what lies around small rooms. It takes
   about 15 minutes, once. Without it these rooms get plainer surroundings.
6. `make -C port/ctr RELEASE=1` builds the game for the console, `build/game3ds/libkatam.a`.
7. Build the app:

```
make -C ctr GAME=1 NET=1 OWN=1 all cia
```

The results are `build/ctr/own/katam-full.cia` for FBI and `katam-full.3dsx` for the Homebrew Launcher. In the HOME Menu it is
"Mirror test build", an app of its own beside a release, so neither replaces the other. They share their saves, in
`/3ds/katam` on the SD card. The picture and the song of the release's banner are not in the repository; a plain picture and a
generated sound take their place.

To check a build as a release is checked, or to make a release, see [tools/release](../tools/release/README.md).

After a change in `katam-port/tools/` or `port/patches/`, begin again at step 4. After one in `port/core`, `port/ppu` or
`port/ctr`, at step 6.
