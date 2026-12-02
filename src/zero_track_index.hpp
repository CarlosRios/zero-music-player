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

struct TrackIndex {
    std::vector<Track> tracks;
    bool incomplete = false;
};

// Run on a worker. No SDL image operations and no changes to the music tree.
TrackIndex indexTracks(const std::string& music, const std::string& cachePath,
                       const std::atomic_bool& cancel, std::atomic_size_t& found);

}  // namespace Zero

#endif
