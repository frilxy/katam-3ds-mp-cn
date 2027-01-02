# 星之卡比 镜之大迷宫 3DS 联机版 · 简体中文版

基于 [nyannurs/katam-3ds-mp 0.14.1](https://github.com/nyannurs/katam-3ds-mp/releases/tag/v0.14.1)，同步至 [7ed160b](https://github.com/nyannurs/katam-3ds-mp/commit/7ed160be12bf26b53a17b2d018baa5d71a2ea422)。**[0.14.1-cn 当前正式版 · 12px](https://github.com/frilxy/katam-3ds-mp-cn/releases/tag/0.14.1-cn)** 不是 GBA ROM 补丁。下方英文原文的下载链接指向上游英文版。

**设置 → 按键设置**：选中动作后按 A，再按想使用的按键。若该键已分配，两项会互换。触摸下屏取消，按 X 恢复默认。摇杆仍控制移动，3DS 外层菜单操作不变。游戏原图中的按键标识仍按默认布局显示，改键后以设置页为准。

- 3DS 界面：主菜单和 HOME 横幅采用透明底中文 LOGO，联机大厅、存档管理、设置、触屏地图（标题显示“地区1 彩虹大道”，玩家列表显示“地区1”标签）、暂停标记及常见错误提示已汉化。
- 游戏内：游戏与小游戏选择、三款小游戏的玩法及难度、收藏室、27 张能力卡、状态栏和常见敌名、上屏世界地图与九张区域地图、右下角九个区域名、教学结束时的 L/R 手机操作说明、结局六段旁白及结束题字。游戏选择、人数弹窗和区域名在合成画面前绘制到独立的图块副本，不改动游戏显存、存档格式或联机模拟。
- 《刹那争食》《十亿吨拳击》《乘星踏浪》赛后选择为“再来一次”和“退出”。比赛排名、地图小图标、制作人员名单、诊断结果和系统键盘自带文字保留原文。移植版单人流程跳过 GBA 标题待机旁白。
- 昵称支持英文字母、数字、`- _ .` 和字库覆盖的简体中文，最多 12 字节（约 4 个汉字）。联机大厅、地图、暂停页和头顶名牌都会显示中文。中文输入使用系统键盘：装了支持拼音的系统键盘替换（例如 [multilingual-keyboard-3ds](https://github.com/frilxy/multilingual-keyboard-3ds)）后，在昵称界面切到拼音即可；没有该键盘时仍可用英文昵称。中文昵称需要所有玩家使用同一构建，旧服务端会拒绝。
- 联机从 3DS 主菜单的“多人游戏”进入，按距离和网络条件选择“本地联机”或“互联网联机”。单人流程内的“等待通信”是原作 GBA 通信线页面，不是 3DS 联机大厅。
- CIA 使用上游测试版 Title ID `000400000FB5E400`，与此前的 RC 是同一应用，不可并存。与上游共用 SD 卡数据，体验前请备份整个 `/3ds/katam/`。已用 Azahar 虚拟手柄验证单人流程，尚未做实体机联机测试。
- 仍需自行提供未修改的美版 ROM（`B8KE`，SHA-1 `274b102b6d940f46861a92b4e65f89a51815c12c`），放在 SD 卡 `/3ds/katam/katam.gba`。日版 `B8KJ` 的旧汉化不能直接替换。联机时请使用相同构建。

系列和角色名参考[任天堂卡比专题](https://www.nintendo.com/tw/character/kirby/about/index.html)和[新星同盟图鉴](https://www.nintendo.com/hk/switch/kirby_star_allies/pc/friends/index.html)，阳伞、石块、睡觉、爆裂等参考[官方复制能力介绍](https://www.nintendo.com/hk/switch/a2jya/copy/)，十亿吨拳击参考[热闹魔法洛亚乐园](https://www.nintendo.com/hk/switch/a2jya/mahoroa/)。同系列术语仅作参考，并非本作官方中文版。各区域名及未查到官译的敌人、能力名为暂译。

中文使用 [缝合像素字体 12px 简体等宽版](https://github.com/TakWolf/fusion-pixel-font/releases/tag/2026.11.10) 的 12px 字模（界面文字和字库内约 1.95 万个常用汉字），授权见 [ctr/fonts/fusion](ctr/fonts/fusion)。已提交字模，正常构建不需要安装字体。修改中文文案或字库后，从该版本的 12px monospaced BDF 压缩包解出简体字库，运行以下命令更新字模：

```sh
python3 ctr/tools/zh_font.py /path/to/fusion-pixel-12px-monospaced-zh_hans.bdf
python3 ctr/test/check_cn.py
```

`zh_font.py` 会同时生成 `ctr/source/ui/zh.inc`、`net/tag_han.h`，并更新 `server/katam_server.py` 中的汉字位图；这三处必须一起重新生成。

主菜单的两档标题纹理及 HOME 横幅已随代码提供。需要更换时，用 Pillow 执行 `python3 ctr/tools/cn_logo.py /path/to/transparent-logo.png`。正常画面使用大图；出现提示框时切换到另行缩放的小图，避免遮挡。

### 构建简中版

先按 [GBA 工程说明](decomp/INSTALL.md) 安装匹配的 agbcc 和依赖，在 `decomp` 放入自己的 `baserom.gba`。另需 devkitARM、libctru、citro2d/3d、3ds-curl、3ds-mbedtls、3ds-zlib、Node.js、Python 3、GNU make、patch、makerom 和 bannertool。下列命令在仓库根目录的 Bash 中运行：

```sh
make -C decomp -j4 compare
source port/env.sh
pmake sync
make -C port/ppu -f Makefile -f test/around.mk around-table
make -C port/ctr RELEASE=1
make -C ctr CN_TEST=1 GAME=1 NET=1 BANNERTOOL=/path/to/bannertool MAKEROM=/path/to/makerom all cia
```

输出在 `build/ctr/cn/`。简中版使用独立的静音横幅，正常运行时游戏音频仍读取玩家自己的 ROM。`AUTO=1` 只用于本地测试，不能作为玩家版分发。

---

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
