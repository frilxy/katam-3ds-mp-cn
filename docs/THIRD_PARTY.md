# Third-party sources

Two projects are part of this repository, each with its whole history:

- [katam](https://github.com/jiangzhengwenjz/katam), the decompilation, in [`decomp/`](../decomp/), joined in at
  commit f88eeeec5425c9d356f4374737670aefa4ac9559.
- [katam-port](https://github.com/sh1ftmaker/katam-port) in [`katam-port/`](../katam-port/), joined in at commit
  0c83b1f12ef93db48659da2f026c716b8124b109. What this port changes in it are commits after that.

The others are fetched separately into `third_party/`:

```
jiangzhengwenjz/agbcc 59b966ed1b8f371856dcf99f1546c2fe89c678ca sha256:7ad2e0e75061c45cd15bb6bb80877c4d71017c5a7339939f2995f7b1aeab7cc4
https://github.com/3DSGuy/Project_CTR/releases/download/makerom-v0.19.0/makerom-v0.19.0-macos_arm64.zip sha256:ea222647bf362d1aa0d8b7570dc65e7968ce6b3d7b103e9cc815a99698d930e0
https://github.com/carstene1ns/3ds-bannertool/releases/download/1.2.3/bannertool-1.2.3.tar.gz sha256:3ae61ff21c7762e75ba37a57f248cc0d6a9d4bff92207c57f7420a86dfbd08e6
https://github.com/azahar-emu/azahar/releases/download/2127.1.1/azahar-macos-arm64-2127.1.1.zip sha256:d5f8642611be4c6cdff71b77f865ed2bbfca0fff4334df710db90e613edeb67c
```

The app links three libraries from devkitPro's packages (`dkp-pacman -S 3ds-curl 3ds-mbedtls 3ds-zlib`), each under
its own licence:

- [curl](https://curl.se/docs/copyright.html) 8.4.0. Copyright (c) 1996 - 2023, Daniel Stenberg, and many
  contributors. The curl licence.
- [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) 2.28.8. Copyright The Mbed TLS Contributors. Apache-2.0.
- [zlib](https://zlib.net/) 1.3.1. Copyright (C) 1995-2024 Jean-loup Gailly and Mark Adler. The zlib licence.
