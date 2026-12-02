# MinUI Zero on the RG35XX Plus

This port is based on Music Player `v1.19.0` with NextUI `v6.15.0` runtime libraries and MinUI Zero `v1.10.1` on the RG35XX Plus.

`launch.sh` belongs at the root of `Tools/h700/Music Player.pak`. It opens the player with its own SDL and compatibility libraries and writes the startup log to `.userdata/h700/logs/music-player.txt`.

`msettings.c` supplies the settings functions the H700 player imports. It uses MinUI Zero’s codec volume and brightness functions, restores Zero’s speaker output gain, and reads the physical volume buttons from evdev. It skips the SDL joystick for the built-in `muOS-Keys` device because the player already reads that device directly.

Build the library with Zig and install the result as `compat/libmsettings.so` inside the Pak.

```sh
zig cc -target aarch64-linux-gnu.2.28 -shared -fPIC -O2 \
  -Wall -Wextra -Werror -Wl,-soname,libmsettings.so \
  ports/minui-zero-h700/msettings.c -o libmsettings.so -ldl -pthread
```

The Pak starts from the [official H700 release](https://github.com/nborodikhin/nextui-music-player/releases/tag/v1.19.0). Its `compat` directory includes `libSDL2-2.0.so.0`, `libSDL2_ttf-2.0.so.0`, `libsamplerate.so.0`, `libzip.so.5`, `libtinyalsa.so.1`, `libbz2.so.1.0`, `liblzma.so.5`, `libzstd.so.1`, and `libcrypto.so.1.1` from the [NextUI v6.15.0 H700 distribution](https://github.com/LoveRetro/NextUI/releases/tag/v6.15.0), and `libsqlite3.so.0` from the [Debian arm64 SQLite package](https://deb.debian.org/debian/pool/main/s/sqlite3/libsqlite3-0_3.34.1-3_arm64.deb). The player also reads `font1.ttf`, `font2.ttf`, and `inputs@2x.png` from `.system/res` on the SD card, supplied by the same NextUI release.
