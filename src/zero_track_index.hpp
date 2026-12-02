#ifndef ZERO_TRACK_INDEX_H
#define ZERO_TRACK_INDEX_H

#include "player.h"

#include <atomic>
#include <string>
#include <vector>

namespace Zero {

struct Track {
    std::string path;
    TrackInfo info{};
};

enum class View { Songs, Albums, Artists };

struct Group {
    std::string name;
    std::string artist;  // Album credit, empty for artist groups
    std::vector<size_t> tracks;
};

struct TrackIndex {
    std::vector<Track> tracks;
    bool incomplete = false;
};

// Run on a worker. No SDL image operations and no changes to the music tree.
TrackIndex indexTracks(const std::string& music, const std::string& cachePath,
                       const std::atomic_bool& cancel, std::atomic_size_t& found);

// Album folders distinguish different records with the same title. Tracks in
// an album are ordered by filename, artists' songs use the index's title order.
std::vector<Group> groupTracks(const std::vector<Track>& tracks, View view);

}  // namespace Zero

#endif
