# katam-3ds-mp

A native New Nintendo 3DS port of *Kirby & The Amazing Mirror* with online co-op for up to 4 players,
using rollback netcode and a small relay server.

**Work in progress.** There is no playable build yet.

| Folder | Contents |
|---|---|
| `server/` | Relay server: one Python 3 file for macOS and Linux, no dependencies |
| `docs/` | Network protocol, diagnostics, third-party sources |
| `ctr/` | 3DS app: menus, lobby, video, sound, saves |
| `port/` | Game port and diagnostics |
| `tools/` | Build and debugging tools |

To host a game, see [server/README.md](server/README.md).

## Game data

No ROM, graphics, music or saves are included. You need your own copy of the USA version.

## Contributors

- [nyannurs](https://github.com/nyannurs)
- [Claude](https://claude.com/claude-code) (Anthropic)

Unofficial fan project, not affiliated with or endorsed by Nintendo or HAL Laboratory.
