#include "zero_track_index.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sqlite3.h>
#include <sys/stat.h>
#include <utility>

namespace Zero {
namespace {

class MetadataCache {
    sqlite3* db = nullptr;
    sqlite3_stmt* read = nullptr;
    sqlite3_stmt* store = nullptr;
    sqlite3_stmt* seen = nullptr;

    bool execute(const char* sql) {
        return sqlite3_exec(db, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
    }

    bool prepare(const char* sql, sqlite3_stmt** statement) {
        return sqlite3_prepare_v2(db, sql, -1, statement, nullptr) == SQLITE_OK;
    }

    static void bindFile(sqlite3_stmt* statement, const std::string& path, const struct stat& st) {
#if defined(__APPLE__)
        const auto stamp = st.st_mtimespec;
#else
        const auto stamp = st.st_mtim;
#endif
        sqlite3_bind_text(statement, 1, path.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(statement, 2, st.st_size);
        sqlite3_bind_int64(statement, 3, stamp.tv_sec);
        sqlite3_bind_int64(statement, 4, stamp.tv_nsec);
    }

public:
    MetadataCache(const MetadataCache&) = delete;
    MetadataCache& operator=(const MetadataCache&) = delete;

    explicit MetadataCache(const std::string& file) {
        if (file.empty()) return;
        if (sqlite3_open(file.c_str(), &db) != SQLITE_OK ||
            !execute("CREATE TABLE IF NOT EXISTS metadata (path TEXT PRIMARY KEY, "
                     "bytes INTEGER, secs INTEGER, nanos INTEGER, title TEXT, "
                     "artist TEXT, album TEXT, duration INTEGER)") ||
            !execute("CREATE TEMP TABLE scanned (path TEXT PRIMARY KEY) WITHOUT ROWID") ||
            !execute("BEGIN") ||
            !prepare("SELECT title, artist, album, duration FROM metadata "
                     "WHERE path=?1 AND bytes=?2 AND secs=?3 AND nanos=?4", &read) ||
            !prepare("REPLACE INTO metadata VALUES (?1,?2,?3,?4,?5,?6,?7,?8)", &store) ||
            !prepare("INSERT OR IGNORE INTO scanned VALUES (?1)", &seen)) {
            fprintf(stderr, "Track metadata cache unavailable\n");
            close();
        }
    }

    void close() {
        sqlite3_finalize(read);
        sqlite3_finalize(store);
        sqlite3_finalize(seen);
        sqlite3_close(db);
        read = store = seen = nullptr;
        db = nullptr;
    }

    ~MetadataCache() { close(); }

    bool lookup(Track& track, const struct stat& st) {
        if (!read) return false;
        bindFile(read, track.path, st);
        bool hit = sqlite3_step(read) == SQLITE_ROW;
        if (hit) {
            auto copy = [&](int column, char* dest, size_t size) {
                const auto* text = reinterpret_cast<const char*>(sqlite3_column_text(read, column));
                snprintf(dest, size, "%s", text ? text : "");
            };
            copy(0, track.info.title, sizeof(track.info.title));
            copy(1, track.info.artist, sizeof(track.info.artist));
            copy(2, track.info.album, sizeof(track.info.album));
            track.info.duration_ms = sqlite3_column_int(read, 3);
        }
        sqlite3_reset(read);
        return hit;
    }

    void remember(const Track& track, const struct stat& st, bool hit) {
        if (!store) return;
        if (!hit) {
            bindFile(store, track.path, st);
            sqlite3_bind_text(store, 5, track.info.title, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(store, 6, track.info.artist, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(store, 7, track.info.album, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(store, 8, track.info.duration_ms);
            sqlite3_step(store);
            sqlite3_reset(store);
        }
        sqlite3_bind_text(seen, 1, track.path.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(seen);
        sqlite3_reset(seen);
    }

    void finish(bool complete) {
        if (!db) return;
        if (complete) execute("DELETE FROM metadata WHERE path NOT IN (SELECT path FROM scanned)");
        if (!execute("COMMIT")) fprintf(stderr, "Could not save track metadata cache\n");
    }
};

// Stable even when two tracks have the same title or differ only in case.
int compareTitle(const char* a, const char* b) {
    auto fold = [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; };
    while (*a && *b) {
        int cmp = fold(*a++) - fold(*b++);
        if (cmp) return cmp;
    }
    return static_cast<unsigned char>(*a) - static_cast<unsigned char>(*b);
}

}  // namespace

TrackIndex indexTracks(const std::string& music, const std::string& cachePath,
                       const std::atomic_bool& cancel, std::atomic_size_t& found) {
    TrackIndex result;
    MetadataCache cache(cachePath);
    std::vector<std::string> directories{music};
    size_t cached = 0;
    while (!directories.empty() && !cancel.load(std::memory_order_relaxed)) {
        std::string dir = std::move(directories.back());
        directories.pop_back();
        DIR* entries = opendir(dir.c_str());
        if (!entries) {
            if (errno != ENOENT || dir != music) result.incomplete = true;
            continue;
        }

        while (!cancel.load(std::memory_order_relaxed)) {
            errno = 0;
            const dirent* entry = readdir(entries);
            if (!entry) {
                if (errno) result.incomplete = true;
                break;
            }
            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0 ||
                strncmp(entry->d_name, "._", 2) == 0) continue;
            Track track;
            track.path = dir + '/' + entry->d_name;
            struct stat st{};
            // Don't follow directory symlinks or walk outside Music/.
            if (lstat(track.path.c_str(), &st) != 0) {
                if (errno != ENOENT) result.incomplete = true;
                continue;
            }
            if (S_ISDIR(st.st_mode)) {
                directories.push_back(std::move(track.path));
                continue;
            }
            if (!S_ISREG(st.st_mode)) continue;
            AudioFormat format = Player_detectFormat(track.path.c_str());
            if (format == AUDIO_FORMAT_UNKNOWN || format == AUDIO_FORMAT_MOD) continue;

            bool hit = cache.lookup(track, st);
            if (!hit && !Player_probeFile(track.path.c_str(), &track.info)) continue;
            cache.remember(track, st, hit);
            cached += hit;
            result.tracks.push_back(std::move(track));
            found.store(result.tracks.size(), std::memory_order_relaxed);
        }
        closedir(entries);
    }

    bool cancelled = cancel.load(std::memory_order_relaxed);
    cache.finish(!cancelled && !result.incomplete);
    if (!cancelled) {
        std::sort(result.tracks.begin(), result.tracks.end(), [](const Track& a, const Track& b) {
            int cmp = compareTitle(a.info.title, b.info.title);
            return cmp ? cmp < 0 : a.path < b.path;
        });
        fprintf(stderr, "Music index: %zu playable track(s), %zu metadata cache hit(s)%s\n",
                result.tracks.size(), cached, result.incomplete ? ", some folders could not be read" : "");
    }
    return result;
}

}  // namespace Zero
