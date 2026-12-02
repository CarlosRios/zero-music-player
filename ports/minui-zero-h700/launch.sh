#!/bin/sh
# Run the Zero UI with the Pak's existing H700 display and audio runtime.
pak_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd) || exit 1
cd "$pak_dir" || exit 1

# Zero's launcher uses SDL's dummy video backend. The Pak uses the H700
# display backend in its private SDL instead.
unset SDL_VIDEODRIVER
export PLATFORM=h700
export DEVICE=rg35xxplus
export SDCARD_PATH="${SDCARD_PATH:-/mnt/mmc}"
export LIBASOUND_THREAD_SAFE=0
export LD_LIBRARY_PATH="$pak_dir/compat:$pak_dir/bin/h700${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"

export USERDATA_PATH="$pak_dir/state"
mkdir -p "$USERDATA_PATH" || exit 1
{
    "$pak_dir/bin/h700/musicplayer.elf" --minui-zero
    status=$?
    printf 'Music Player exit status: %s\n' "$status"
    exit "$status"
} > "$USERDATA_PATH/music-player.log" 2>&1
