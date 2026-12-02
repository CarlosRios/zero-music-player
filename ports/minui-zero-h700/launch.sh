#!/bin/sh
# Launch the H700 NextUI release with its private runtime on MinUI Zero.
pak_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd) || exit 1
cd "$pak_dir" || exit 1

# MinUI Zero uses SDL's dummy video backend for the launcher. The player
# needs the H700 display backend in NextUI's bundled SDL.
unset SDL_VIDEODRIVER
export PLATFORM=h700
export DEVICE=rg35xxplus
export LIBASOUND_THREAD_SAFE=0
export LD_LIBRARY_PATH="$pak_dir/compat:$pak_dir/bin/h700${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"

# NextUI's hardware settings use a different file format from Zero's.
export USERDATA_PATH="$pak_dir/state"
log_dir="${LOGS_PATH:-$SDCARD_PATH/.userdata/h700/logs}"
mkdir -p "$USERDATA_PATH" "$log_dir" || exit 1
{
    for resource in font1.ttf inputs@2x.png; do
        if [ ! -r "/mnt/SDCARD/.system/res/$resource" ]; then
            printf 'Missing required NextUI resource: %s\n' "$resource"
            exit 1
        fi
    done
    "$pak_dir/bin/h700/musicplayer.elf"
    status=$?
    printf 'Music Player exit status: %s\n' "$status"
    exit "$status"
} > "$log_dir/music-player.txt" 2>&1
