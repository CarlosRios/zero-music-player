# Zero Music Player for the RG35XX Plus

This Pak targets MinUI Zero v1.10.1 on the RG35XX Plus. It keeps the upstream playback engine and the H700 display/input runtime. The Music Player menu shows Now Playing or Resume when available, followed by Songs, Albums, and Artists above the existing sections.

## Use the player

Put audio in `Music/` on the card. The catalog scans that folder and its subfolders. Songs sorts by title and uses the filename without its extension as a fallback. Albums groups tagged releases by folder, keeping common CD and Disc subfolders together, and uses the folder name when tags are missing. Artists groups by the artist tag. It skips unreadable audio and doesn't follow symlinks. Indexing caches titles, artists and durations in the Pak's `state/` folder. Artwork stays out of the index. Only the visible track rows and the compact Now Playing preview request thumbnails. The player reads embedded covers first, then `cover.jpg`, `cover.png`, `folder.jpg`, or `folder.png` next to the track.

- D-pad up/down moves by a track. Left/right moves by a page.
- A opens a group or starts the selected song. Playback uses the songs in the current view. The full player keeps lyrics, the live spectrum, seek, shuffle, repeat, and its playback controls.
- X reopens the full player for the track in the compact Now Playing strip.
- Radio, Podcasts, Settings, and the Library with Playlists, Files, and Downloader are below the three catalog entries.
- B returns from the full player to the list, from songs to their group, and from a catalog view to the Music Player menu.
- The physical volume buttons control the firmware mixer. Hold Menu and press volume + or − to adjust brightness.

The native UI uses the exact BPreplay face, pill sprites, and button hints from the [official H700 image](https://github.com/Zero-Labs-CFW/MinUI-Zero/releases/tag/v1.10.1). It reads `.system/res/BPreplayBold-unhinted.otf` and `.system/res/assets@1.875x.png` for the 1.875× interface. The Pak also reads `.system/res/assets@2x.png` for compatibility and as a fallback. It doesn't use NextUI's theme, fonts, or input sprite sheet.

## Build and install

Build the release binary with the upstream toolchain:

```sh
./dev deps fetch
./dev build h700 --release
```

With the previous MinUI Zero port already on the card, replace these files in `Tools/h700/Music Player.pak`:

| Source | Pak destination |
| --- | --- |
| `bin/h700/musicplayer.elf` | `bin/h700/musicplayer.elf` |
| `ports/minui-zero-h700/launch.sh` | `launch.sh` |
| `libmsettings.so` built from the shim below | `compat/libmsettings.so` |

Keep the Pak's other private libraries. The launcher writes to `state/music-player.log`. The index, settings database, artwork and lyrics caches, and log stay in the Pak. The first launch copies the previous settings and playlists database there if one exists, without changing the original. Don't overwrite or reflash the card to install this update.

For a fresh Pak, the starting layout is the [upstream H700 Pak](https://github.com/nborodikhin/nextui-music-player/releases/tag/v1.19.0). The private `compat/` directory contains `libSDL2-2.0.so.0`, `libSDL2_ttf-2.0.so.0`, `libsamplerate.so.0`, `libzip.so.5`, `libtinyalsa.so.1`, `libbz2.so.1.0`, `liblzma.so.5`, `libzstd.so.1`, and `libcrypto.so.1.1` from the [NextUI v6.15.0 H700 distribution](https://github.com/LoveRetro/NextUI/releases/tag/v6.15.0). It also contains `libsqlite3.so.0` from the [Debian arm64 SQLite package](https://deb.debian.org/debian/pool/main/s/sqlite3/libsqlite3-0_3.34.1-3_arm64.deb).

Build the MinUI Zero mixer/input shim and place it at `compat/libmsettings.so`. The shim routes volume and brightness to the firmware and uses Zero's normal codec gain. It prevents the built-in `muOS-Keys` pad from being read twice as both SDL joystick and evdev, which would let volume − act as B.

```sh
zig cc -target aarch64-linux-gnu.2.28 -shared -fPIC -O2 \
  -Wall -Wextra -Werror -Wl,-soname,libmsettings.so \
  ports/minui-zero-h700/msettings.c -o libmsettings.so -ldl -pthread
```

After confirming the new build launches on the RG35XX Plus and no other Pak depends on them, remove the three files that the older port added to `.system/res`: `font1.ttf`, `font2.ttf`, and `inputs@2x.png`. Leave all stock assets in place.

## Verification

On the handheld, open **Tools → Music Player** with tracks in at least one nested folder. Check that Songs, Albums, and Artists appear above Library, that groups open the right songs, and that A opens the full Now Playing screen with normal speaker gain. Check lyrics and the live spectrum, then use B to go back and X to reopen playback. Return to the main menu during playback and check that Now Playing appears first. Press both volume buttons and confirm volume − doesn't exit. Press B to return to Tools. A second launch should reuse the tag cache, as reported in `state/music-player.log`.

For local index tests, run `make -C test bin/test_zero_track_index` and `test/bin/test_zero_track_index`. A debug desktop build using a 640×480 platform profile also accepts `--minui-zero --test-control` with `SDCARD_PATH` pointing to a fixture card with the stock assets and `USERDATA_PATH` set to a writable test directory.
