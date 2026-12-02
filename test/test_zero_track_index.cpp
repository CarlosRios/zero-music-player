#include "zero_track_index.hpp"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unistd.h>

namespace fs = std::filesystem;

static int probes;

AudioFormat Player_detectFormat(const char* file) {
    auto ext = fs::path(file).extension();
    if (ext == ".wav") return AUDIO_FORMAT_WAV;
    if (ext == ".mod") return AUDIO_FORMAT_MOD;
    return AUDIO_FORMAT_UNKNOWN;
}

bool Player_probeFile(const char* file, TrackInfo* info) {
    ++probes;
    auto stem = fs::path(file).stem();
    if (stem == "broken") return false;
    snprintf(info->title, sizeof(info->title), "%s", stem.c_str());
    snprintf(info->artist, sizeof(info->artist), "%s", "Artist");
    info->duration_ms = 2468;
    return true;
}

int main() {
    char temp[] = "/tmp/zero-track-index-XXXXXX";
    assert(mkdtemp(temp));
    fs::path base(temp), music = base / "Music", nested = music / "a" / "b";
    fs::create_directories(nested);
    auto build = [&](const fs::path& path) { std::ofstream(path) << "sample"; };
    build(music / "Zebra.wav");
    build(nested / "áudio.wav");
    build(nested / "Alpha.wav");
    build(nested / "broken.wav");
    build(nested / "ignored.mod");
    build(nested / "._AppleDouble.wav");
    build(base / "outside.wav");
    fs::create_symlink(base / "outside.wav", nested / "escape.wav");
    fs::create_directory_symlink(music, nested / "loop");

    std::atomic_bool cancel = false;
    std::atomic_size_t found = 0;
    auto cache = (base / "metadata.sqlite").string();
    auto scan = [&] { return Zero::indexTracks(music.string(), cache, cancel, found); };
    auto result = scan();
    assert(!result.incomplete && result.tracks.size() == 3 && found == 3 && probes == 4);
    assert(strcmp(result.tracks[0].info.title, "Alpha") == 0);
    assert(strcmp(result.tracks[1].info.title, "Zebra") == 0);
    assert(strcmp(result.tracks[2].info.title, "áudio") == 0);

    result = scan();
    assert(result.tracks.size() == 3 && probes == 5); // Only the broken file is retried.
    assert(strcmp(result.tracks[0].info.artist, "Artist") == 0 && result.tracks[0].info.duration_ms == 2468);

    std::ofstream(nested / "Alpha.wav", std::ios::app) << "modified";
    fs::remove(music / "Zebra.wav");
    result = scan();
    assert(result.tracks.size() == 2 && probes == 7);

    cancel = true;
    assert(scan().tracks.empty() && probes == 7);
    cancel = false;
    result = scan();
    assert(result.tracks.size() == 2 && probes == 8);

    fs::remove_all(base);
    puts("Zero track index tests passed");
}
