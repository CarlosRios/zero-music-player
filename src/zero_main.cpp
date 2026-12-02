#include "zero_main.hpp"

#include <SDL2/SDL_image.h>
#include <SDL2/SDL_ttf.h>
#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <numeric>
#include <span>
#include <string>
#include <sqlite3.h>
#include <thread>
#include <utility>
#include <vector>
#include <unistd.h>

extern "C" {
#include <msettings.h>
#include "defines.h"
#include "api.h"
}

#include "background.h"
#include "db.h"
#include "file_utils.h"
#include "module_common.h"
#include "module_player.h"
#include "test_control.h"
#include "ui_utils.h"

namespace {

using Zero::Track;
using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_FreeSurface)>;

constexpr int Width = 640, Height = 480;
constexpr int Rows = 5;
constexpr size_t NoTrack = static_cast<size_t>(-1);

constexpr SDL_Color White{255, 255, 255, 255}, Black{0, 0, 0, 255};
constexpr SDL_Color Gray{153, 153, 153, 255}, Dark{38, 38, 38, 255};
constexpr SDL_Color DarkText{102, 102, 102, 255};

struct CatalogData {
    Zero::TrackIndex library;
    std::vector<Zero::Group> albums, artists;
    std::vector<size_t> allSongs;
};

class SessionCatalog {
    CatalogData data;
    std::atomic_bool cancelled{false}, done{false};
    std::atomic_size_t found{0};
    unsigned revision = 0;
    std::thread scanner;

    void start() {
        if (scanner.joinable()) scanner.join();
        done = false;
        found = 0;
        revision = get_music_library_revision();
        const std::string cache = std::string(getenv("ZERO_MUSIC_STATE_PATH")) + "/track-index-v1.sqlite";
        scanner = std::thread([this, cache] {
            data = {};
            data.library = Zero::indexTracks(get_music_path(), cache, cancelled, found);
            if (cancelled.load(std::memory_order_relaxed)) return;
            const auto& tracks = data.library.tracks;
            data.albums = Zero::groupTracks(tracks, Zero::View::Albums);
            data.artists = Zero::groupTracks(tracks, Zero::View::Artists);
            data.allSongs.resize(tracks.size());
            std::iota(data.allSongs.begin(), data.allSongs.end(), size_t{0});
            done.store(true, std::memory_order_release);
        });
    }

public:
    ~SessionCatalog() { shutdown(); }

    void open() {
        if (!scanner.joinable() || (done.load(std::memory_order_acquire) &&
            (revision != get_music_library_revision() || data.library.incomplete))) start();
    }

    const CatalogData* ready() {
        if (!done.load(std::memory_order_acquire)) return nullptr;
        // A download can finish while the first view is waiting for its catalog.
        if (revision != get_music_library_revision()) {
            start();
            return nullptr;
        }
        return &data;
    }

    size_t count() const { return found.load(std::memory_order_relaxed); }

    void shutdown() {
        cancelled = true;
        if (scanner.joinable()) scanner.join();
    }
};

SessionCatalog sessionCatalog;

static int coverSize() {
    return GFX_menuScale(21);
}

class VisibleCovers {
    struct Entry {
        size_t track;
        bool requested = false;
        Surface image{nullptr, SDL_FreeSurface};
    };
    std::mutex mutex;
    std::condition_variable work;
    std::vector<Entry> entries;
    const std::vector<Track>* tracks = nullptr;
    bool stopping = false;
    std::atomic_bool updated{false};
    std::thread worker;

    static Surface load(const std::string& file) {
        Surface source(Player_readEmbeddedArt(file.c_str()), SDL_FreeSurface);
        if (!source) {
            const std::string folder = file.substr(0, file.find_last_of('/') + 1);
            for (const char* name : {"cover.jpg", "cover.png", "folder.jpg", "folder.png"}) {
                source.reset(IMG_Load((folder + name).c_str()));
                if (source) break;
            }
        }
        if (!source || source->w <= 0 || source->h <= 0) return {nullptr, SDL_FreeSurface};

        const int side = coverSize();
        // Convert paletted PNGs and JPEGs before a scaled blit into an RGBA surface.
        Surface rgba(SDL_ConvertSurfaceFormat(source.get(), SDL_PIXELFORMAT_ARGB8888, 0), SDL_FreeSurface);
        if (!rgba) return {nullptr, SDL_FreeSurface};
        Surface thumbnail(SDL_CreateRGBSurfaceWithFormat(0, side, side, 32, SDL_PIXELFORMAT_ARGB8888),
                          SDL_FreeSurface);
        if (!thumbnail) return {nullptr, SDL_FreeSurface};
        SDL_FillRect(thumbnail.get(), nullptr, SDL_MapRGB(thumbnail->format, Dark.r, Dark.g, Dark.b));
        int longest = std::max(rgba->w, rgba->h);
        int w = std::max(1, int(int64_t(rgba->w) * side / longest));
        int h = std::max(1, int(int64_t(rgba->h) * side / longest));
        SDL_Rect dest{(side - w) / 2, (side - h) / 2, w, h};
        if (SDL_BlitScaled(rgba.get(), nullptr, thumbnail.get(), &dest) != 0)
            return {nullptr, SDL_FreeSurface};
        return thumbnail;
    }

    void loop() {
        std::unique_lock lock(mutex);
        while (!stopping) {
            auto next = std::find_if(entries.begin(), entries.end(), [](const auto& entry) {
                return !entry.requested;
            });
            if (next == entries.end()) {
                work.wait(lock);
                continue;
            }

            const size_t track = next->track;
            next->requested = true;
            const std::string& path = (*tracks)[track].path;
            lock.unlock();
            Surface image = load(path);
            lock.lock();
            auto slot = std::find_if(entries.begin(), entries.end(), [&](const auto& entry) {
                return entry.track == track;
            });
            // Scrolls may evict an in-flight request. Never retain an off-screen result.
            if (slot != entries.end()) {
                slot->requested = true;
                slot->image = std::move(image);
                updated = true;
            }
        }
    }

public:
    VisibleCovers() : worker(&VisibleCovers::loop, this) {}
    ~VisibleCovers() {
        {
            std::lock_guard lock(mutex);
            stopping = true;
        }
        work.notify_one();
        worker.join();
    }

    void show(const std::vector<Track>& library, std::span<const size_t> visible, size_t playing) {
        std::lock_guard lock(mutex);
        tracks = &library;
        std::erase_if(entries, [&](const auto& entry) {
            return std::find(visible.begin(), visible.end(), entry.track) == visible.end() &&
                   entry.track != playing;
        });
        auto add = [&](size_t track) {
            if (std::none_of(entries.begin(), entries.end(), [&](const auto& entry) {
                return entry.track == track;
            })) entries.push_back(Entry{track});
        };
        for (size_t track : visible) add(track);
        // The compact Now Playing preview is itself visible even when the track row isn't.
        if (playing != NoTrack) add(playing);
        work.notify_one();
    }

    bool takeUpdate() { return updated.exchange(false); }

    // Only the drawing thread evicts entries. Once published, each surface is immutable.
    void draw(size_t track, SDL_Surface* screen, SDL_Rect dest) {
        std::lock_guard lock(mutex);
        auto entry = std::find_if(entries.begin(), entries.end(), [&](const auto& item) {
            return item.track == track;
        });
        if (entry != entries.end() && entry->image) {
            SDL_BlitSurface(entry->image.get(), nullptr, screen, &dest);
        } else {
            SDL_FillRect(screen, &dest, SDL_MapRGB(screen->format, Dark.r, Dark.g, Dark.b));
        }
    }
};

class StockUI {
    SDL_Surface* screen;

    void fill(SDL_Rect area, SDL_Color color) const {
        SDL_FillRect(screen, &area, SDL_MapRGB(screen->format, color.r, color.g, color.b));
    }

    int measure(TTF_Font* face, const char* content) const {
        int width = 0;
        TTF_SizeUTF8(face, content, &width, nullptr);
        return width;
    }

    void text(const char* content, TTF_Font* face, SDL_Color color, SDL_Rect box, int align = 0) const {
        if (!content || !*content || box.w < 1) return;
        std::string clipped = content;
        if (measure(face, content) > box.w) {
            const char* ellipsis = "...";
            if (measure(face, ellipsis) > box.w) return;
            do {
                if (clipped.empty()) break;
                size_t last = clipped.size() - 1;
                while (last > 0 && (static_cast<unsigned char>(clipped[last]) & 0xc0) == 0x80) --last;
                clipped.resize(last);
            } while (measure(face, (clipped + ellipsis).c_str()) > box.w);
            clipped += ellipsis;
        }
        Surface glyphs(TTF_RenderUTF8_Blended(face, clipped.c_str(), color), SDL_FreeSurface);
        if (!glyphs) return;
        SDL_Rect dest{box.x + (box.w - glyphs->w) * align / 2, box.y + (box.h - glyphs->h) / 2, 0, 0};
        SDL_BlitSurface(glyphs.get(), nullptr, screen, &dest);
    }

    static std::string time(int ms) {
        int seconds = std::max(0, ms) / 1000;
        char text[24];
        if (seconds >= 3600)
            snprintf(text, sizeof(text), "%d:%02d:%02d", seconds / 3600, seconds / 60 % 60, seconds % 60);
        else
            snprintf(text, sizeof(text), "%d:%02d", seconds / 60, seconds % 60);
        return text;
    }

public:
    explicit StockUI(SDL_Surface* s) : screen(s) {}

    void draw(const Zero::TrackIndex& index, std::span<const size_t> songs,
              const std::vector<Zero::Group>* groups, bool albumGroups, const char* title,
              size_t selected, size_t top, size_t playing, VisibleCovers& covers, bool indexing,
              size_t found, bool failed, int statusIndicator, PlayerState state,
              int position, int duration) const {
        const int padding = GFX_menuScale(10);
        const int rowTop = GFX_menuScale(5 + PILL_SIZE);
        const int rowHeight = GFX_menuScale(PILL_SIZE);
        const int side = coverSize();
        const int artworkX = padding + GFX_menuScale(11);
        const int textX = artworkX + side + GFX_menuScale(7);
        const int right = Width - artworkX;
        const int detailsWidth = GFX_menuScale(60);
        const int detailsX = right - detailsWidth;
        const int textGap = GFX_menuScale(5);
        const int nowTop = GFX_menuScale(5 + PILL_SIZE * (Rows + 1) + 8);

        fill({0, 0, Width, Height}, Black);
        int statusWidth = GFX_blitHardwareGroup(screen, statusIndicator);
        const auto& list = index.tracks;
        const size_t total = groups ? groups->size() : songs.size();
        char count[64];
        if (indexing) snprintf(count, sizeof(count), "%zu found", found);
        else if (total > Rows)
            snprintf(count, sizeof(count), "%zu / %zu", selected + 1, total);
        else {
            const char* unit = groups ? (albumGroups ? (total == 1 ? "album" : "albums")
                                                   : (total == 1 ? "artist" : "artists"))
                                       : (total == 1 ? "song" : "songs");
            snprintf(count, sizeof(count), "%zu %s", total, unit);
        }
        const int headerY = GFX_menuScale(5);
        const int countWidth = measure(font.small, count);
        const int countX = Width - 2 * headerY - statusWidth - countWidth;
        text(title, font.large, White, {padding, headerY, countX - padding - textGap, rowHeight});
        text(count, font.small, Gray, {countX, headerY, countWidth, rowHeight}, 2);

        if (indexing || total == 0) {
            text(indexing ? "Indexing Music..." : (index.incomplete ? "Could not read Music/" : "No playable tracks"),
                 font.large, White, {padding, Height / 3, Width - 2 * padding, rowHeight}, 1);
            if (!indexing && !index.incomplete)
                text("Add music to Music/ on your SD card", font.small, Gray,
                     {padding, Height / 3 + rowHeight, Width - 2 * padding, GFX_menuScale(19)}, 1);
        }

        for (size_t row = top; row < total && row < top + Rows; ++row) {
            int y = GFX_menuScale(5 + PILL_SIZE * (1 + static_cast<int>(row - top)));
            bool focus = row == selected;
            SDL_Rect rowRect{padding, y, Width - 2 * padding, rowHeight};
            if (focus) GFX_blitPill(ASSET_WHITE_PILL, screen, &rowRect);
            const SDL_Color primary = focus ? Black : White;
            const SDL_Color secondary = focus ? DarkText : Gray;
            const SDL_Rect cover{artworkX, y + (rowHeight - side) / 2, side, side};

            const char* name;
            const char* artist;
            std::string details;
            int x = textX;
            if (groups) {
                const auto& group = (*groups)[row];
                if (albumGroups) covers.draw(group.tracks.front(), screen, cover);
                else x = artworkX;
                name = group.name.c_str();
                artist = group.artist.c_str();
                details = std::to_string(group.tracks.size()) + (group.tracks.size() == 1 ? " song" : " songs");
            } else {
                size_t track = songs[row];
                const TrackInfo& info = list[track].info;
                covers.draw(track, screen, cover);
                name = info.title;
                artist = info.artist;
                if (info.duration_ms > 0) details = time(info.duration_ms);
            }

            int nameWidth = (details.empty() ? right : detailsX - textGap) - x;
            int nameHeight = artist[0] ? GFX_menuScale(16) : rowHeight;
            text(name, font.medium, primary, {x, y, nameWidth, nameHeight});
            text(artist, font.tiny, secondary, {x, y + nameHeight, nameWidth, GFX_menuScale(12)});
            text(details.c_str(), font.tiny, secondary, {detailsX, y, detailsWidth, rowHeight}, 2);
        }
        const int arrowX = (Width - GFX_menuScale(24)) / 2;
        if (top > 0) GFX_blitMenuAsset(ASSET_SCROLL_UP, screen, arrowX, rowTop - GFX_menuScale(6));
        if (top + Rows < total)
            GFX_blitMenuAsset(ASSET_SCROLL_DOWN, screen, arrowX, nowTop - GFX_menuScale(7));

        const int panelWidth = Width - 2 * padding;
        fill({padding, nowTop, panelWidth, GFX_menuScale(1)}, Dark);
        if (playing != NoTrack) {
            const int panelTextX = padding + side + textGap;
            const int progressWidth = GFX_menuScale(90);
            const int progressX = Width - padding - progressWidth;
            const int panelTextWidth = progressX - panelTextX - textGap;
            covers.draw(playing, screen, {padding, nowTop + GFX_menuScale(2), side, side});
            text(state == PLAYER_STATE_PAUSED ? "PAUSED" : "NOW PLAYING",
                 font.tiny, Gray, {panelTextX, nowTop + GFX_menuScale(1), panelTextWidth, GFX_menuScale(10)});
            text(list[playing].info.title, font.small, White,
                 {panelTextX, nowTop + GFX_menuScale(11), panelTextWidth, GFX_menuScale(12)});
            std::string stamp = time(position);
            if (duration > 0) stamp += " / " + time(duration);
            text(stamp.c_str(), font.tiny, Gray,
                 {progressX, nowTop + GFX_menuScale(2), progressWidth, GFX_menuScale(13)}, 2);
            if (duration > 0) {
                SDL_Rect progress{progressX, nowTop + GFX_menuScale(17), progressWidth, GFX_menuScale(2)};
                fill(progress, Dark);
                progress.w = static_cast<int>(progressWidth * int64_t(std::clamp(position, 0, duration)) / duration);
                if (progress.w > 0) fill(progress, White);
            }
        } else {
            text(failed ? "COULD NOT PLAY TRACK" : "NOT PLAYING", font.tiny, Gray,
                 {padding, nowTop + GFX_menuScale(2), panelWidth, GFX_menuScale(22)});
        }

        const char* back[] = {"B", "BACK", nullptr};
        blit_button_group(back, false, screen, false);
        const char* play[] = {"A", groups ? "OPEN" : "PLAY", nullptr};
        const char* player[] = {"X", "PLAYER", nullptr};
        const char* both[] = {"X", "PLAYER", play[0], play[1], nullptr};
        if (playing != NoTrack) blit_button_group(total ? both : player, true, screen, true);
        else if (total) blit_button_group(play, false, screen, true);
    }
};

// Enter the existing full player on the displayed song queue. A real
// database id is used when the legacy Files/Playlists scanner already knows it.
ModuleExitReason openPlayback(DisplayContext* display, const std::vector<Track>& library,
                              std::span<const size_t> songs, size_t selected) {
    const auto& song = library[selected];
    if (Background_getActive() == BG_MUSIC && PlayerModule_isActive() &&
        song.path == Player_getCurrentFile()) {
        return PlayerModule_run(display, true);
    }

    std::vector<PlaylistTrack> queue;
    queue.reserve(songs.size());
    size_t queueIndex = 0;
    for (size_t i : songs) {
        const auto& entry = library[i];
        PlaylistTrack track{};
        if (entry.path.size() >= sizeof(track.path)) {
            if (i == selected) return MODULE_EXIT_BACK;
            continue;
        }
        snprintf(track.path, sizeof(track.path), "%s", entry.path.c_str());
        snprintf(track.name, sizeof(track.name), "%s", entry.info.title);
        track.format = Player_detectFormat(track.path);
        char relative[512];
        if (get_music_relpath(track.path, relative, sizeof(relative))) {
            if (DbFileResult* row = Db_getFileByPath(relative)) {
                track.file_id = row->file.id;
                Db_freeResult(row);
            }
        }
        if (i == selected) queueIndex = queue.size();
        queue.push_back(track);
    }
    fprintf(stderr, "Opening full player: %s\n", song.path.c_str());
    return PlayerModule_runWithPlaylist(display, queue.data(), static_cast<int>(queue.size()),
                                        static_cast<int>(queueIndex), 0);
}

// Keep previous playlists and settings visible, while leaving the old file
// untouched. SQLite's online backup includes a legacy database's WAL.
void migrateLegacyDatabase(const std::string& card, const std::string& state) {
    const std::string old = card + "/.userdata/shared/music-player/music-player.db";
    const std::string dest = state + "/music-player.db";
    if (access(dest.c_str(), F_OK) == 0 || access(old.c_str(), R_OK) != 0) return;
    const std::string temporary = dest + ".migration";
    unlink(temporary.c_str());
    sqlite3 *source = nullptr, *target = nullptr;
    bool copied = false;
    if (sqlite3_open_v2(old.c_str(), &source, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK &&
        sqlite3_open(temporary.c_str(), &target) == SQLITE_OK) {
        if (sqlite3_backup* backup = sqlite3_backup_init(target, "main", source, "main")) {
            const int result = sqlite3_backup_step(backup, -1);
            copied = sqlite3_backup_finish(backup) == SQLITE_OK && result == SQLITE_DONE;
        }
    }
    sqlite3_close(target);
    sqlite3_close(source);
    if (!copied || rename(temporary.c_str(), dest.c_str()) != 0) {
        fprintf(stderr, "Could not copy the existing Music Player database into the Pak\n");
        unlink(temporary.c_str());
    }
}

}  // namespace

bool Zero_configure() {
    const char* card = getenv("SDCARD_PATH");
    const char* state = getenv("USERDATA_PATH");
    if (!card || !*card || !state || !*state) {
        fprintf(stderr, "Launch from the MinUI Zero Pak (missing SDCARD_PATH/USERDATA_PATH)\n");
        return false;
    }
    const std::string resources = std::string(card) + "/.system/res";
    for (const char* name : {"/assets@2x.png", "/BPreplayBold-unhinted.otf"}) {
        if (access((resources + name).c_str(), R_OK) != 0) {
            fprintf(stderr, "Missing stock MinUI Zero asset: %s%s\n", resources.c_str(), name);
            return false;
        }
    }
    const std::string music = std::string(card) + "/Music";
    migrateLegacyDatabase(card, state);
    return setenv("ZERO_MUSIC_RES_PATH", resources.c_str(), 1) == 0 &&
           setenv("ZERO_MUSIC_STATE_PATH", state, 1) == 0 &&
           setenv("ZERO_MUSIC_ROOT", music.c_str(), 1) == 0;
}

void Zero_shutdownCatalog() {
    sessionCatalog.shutdown();
}

ModuleExitReason Zero_runCatalog(DisplayContext* display, Zero::View view) {
    SDL_Surface* screen = DisplayHelper_getSurface(display);
    StockUI ui(screen);
    if (!screen || screen->w != Width || screen->h != Height) {
        fprintf(stderr, "Could not open the MinUI Zero catalog: %s\n", SDL_GetError());
        return MODULE_EXIT_QUIT;
    }

    static std::string lastSong;
    const CatalogData empty;
    const CatalogData* catalog = &empty;
    sessionCatalog.open();
    VisibleCovers covers;
    bool indexing = true, dirty = true, failed = false;
    size_t group = NoTrack, playing = NoTrack;
    struct Cursor { size_t selected = 0, top = 0; };
    Cursor songsCursor, groupsCursor;
    int volume = GetVolume();
    uint32_t volumeUntil = 0;
    bool volumeVisible = false;
    int lastSecond = -1, showSetting = 0;
    PlayerState lastState = PLAYER_STATE_STOPPED;
    std::string activePath;
    ModuleExitReason result = MODULE_EXIT_QUIT;

    auto reveal = [&](Cursor& cursor, size_t row) {
        cursor.selected = row;
        if (row < cursor.top) cursor.top = row;
        if (row >= cursor.top + Rows) cursor.top = row - Rows + 1;
        dirty = true;
    };
    auto find = [&](const std::string& path) {
        const auto& tracks = catalog->library.tracks;
        auto entry = std::find_if(tracks.begin(), tracks.end(),
                                  [&](const auto& item) { return item.path == path; });
        return entry == tracks.end() ? NoTrack : static_cast<size_t>(entry - tracks.begin());
    };

    TestControl_setDirectSurface(screen);
    TestControl_setDirectScanPending(true);
    size_t lastFound = 0;
    while (!ModuleCommon_isQuitRequested()) {
        ModuleCommon_frameBegin();
        Background_tick();
        const CatalogData* ready = indexing ? sessionCatalog.ready() : nullptr;
        if (ready) {
            catalog = ready;
            indexing = false;
            if (view == Zero::View::Songs) {
                if (size_t remembered = find(lastSong); remembered != NoTrack) reveal(songsCursor, remembered);
            }
            activePath.clear();
            TestControl_setDirectScanPending(false);
            dirty = true;
        }
        GlobalInputResult global = ModuleCommon_handleGlobalInput(screen, &showSetting, HELP_MAIN_MENU);
        if (global.should_quit) break;
        dirty |= global.dirty;

        bool showGroups = view != Zero::View::Songs && group == NoTrack;
        bool albums = view == Zero::View::Albums;
        const auto& library = catalog->library;
        const auto& groups = albums ? catalog->albums : catalog->artists;
        const auto& allSongs = catalog->allSongs;
        std::span<const size_t> songs = group == NoTrack ? allSongs : groups[group].tracks;
        Cursor& cursor = showGroups ? groupsCursor : songsCursor;
        size_t total = showGroups ? groups.size() : songs.size();
        const char* file = Background_getActive() == BG_MUSIC && PlayerModule_isActive()
                               ? Player_getCurrentFile() : "";
        if (activePath != file) {
            activePath = file;
            playing = find(activePath);
            dirty = true;
        }

        if (!global.input_consumed) {
            if (PAD_justPressed(BTN_B)) {
                if (group != NoTrack) {
                    group = NoTrack;
                    dirty = true;
                    continue;
                }
                result = MODULE_EXIT_BACK;
                break;
            }

            if (total) {
                auto pressed = [](int btn) { return PAD_justPressed(btn) || PAD_justRepeated(btn); };
                if (pressed(BTN_UP)) {
                    if (cursor.selected > 0) reveal(cursor, cursor.selected - 1);
                    else if (PAD_justPressed(BTN_UP)) reveal(cursor, total - 1);
                } else if (pressed(BTN_DOWN)) {
                    if (cursor.selected + 1 < total) reveal(cursor, cursor.selected + 1);
                    else if (PAD_justPressed(BTN_DOWN)) reveal(cursor, 0);
                } else if (pressed(BTN_LEFT)) {
                    reveal(cursor, cursor.selected > Rows ? cursor.selected - Rows : 0);
                } else if (pressed(BTN_RIGHT)) {
                    reveal(cursor, std::min(cursor.selected + Rows, total - 1));
                }
                if (view == Zero::View::Songs) lastSong = library.tracks[songs[cursor.selected]].path;
            }

            bool reopen = playing != NoTrack && PAD_justPressed(BTN_X);
            if (!reopen && total && PAD_justPressed(BTN_A) && showGroups) {
                group = cursor.selected;
                songsCursor = Cursor{};
                failed = false;
                dirty = true;
                continue;
            }
            if (reopen || (total && PAD_justPressed(BTN_A) && !showGroups)) {
                size_t track = reopen ? playing : songs[cursor.selected];
                if (reopen && !showGroups) {
                    auto foundRow = std::find(songs.begin(), songs.end(), playing);
                    if (foundRow != songs.end()) reveal(cursor, size_t(foundRow - songs.begin()));
                }
                covers.show(library.tracks, {}, NoTrack);
                TestControl_setDirectSurface(nullptr);
                ModuleExitReason playback = openPlayback(display, library.tracks, songs, track);
                TestControl_setDirectSurface(screen);
                if (playback == MODULE_EXIT_QUIT) break;
                failed = playback == MODULE_EXIT_BACK;
                dirty = true;
                continue;
            }
        }
        if (dirty) {
            std::array<size_t, Rows> visible{};
            size_t size = 0;
            for (size_t row = cursor.top; row < total && row < cursor.top + Rows; ++row) {
                if (!showGroups) visible[size++] = songs[row];
                else if (albums) visible[size++] = groups[row].tracks.front();
            }
            covers.show(library.tracks, std::span(visible).first(size), playing);
        }

        uint32_t now = SDL_GetTicks();
        int currentVolume = GetVolume();
        if (currentVolume != volume) {
            fprintf(stderr, "Volume: %d -> %d\n", volume, currentVolume);
            volume = currentVolume;
            volumeUntil = now + 1500;
            dirty = true;
        }
        bool showVolume = SDL_TICKS_PASSED(volumeUntil, now) && now != volumeUntil;
        int position = playing != NoTrack ? Player_getPosition() : 0;
        PlayerState state = Player_getState();
        size_t currentFound = indexing ? sessionCatalog.count() : 0;
        bool newArt = covers.takeUpdate();
        int powerDirty = dirty;
        ModuleCommon_PWR_update(&powerDirty, &showSetting);
        if (powerDirty || newArt || (indexing && currentFound != lastFound) ||
            position / 1000 != lastSecond || state != lastState || showVolume != volumeVisible) {
            const char* title = group != NoTrack ? groups[group].name.c_str()
                               : view == Zero::View::Songs ? "Songs" : albums ? "Albums" : "Artists";
            ui.draw(library, songs, showGroups ? &groups : nullptr, albums, title, cursor.selected,
                    cursor.top, playing, covers, indexing, currentFound, failed,
                    showVolume ? INDICATOR_VOLUME : showSetting, state, position, Player_getDuration());
            ModuleCommon_markSurfaceDrawn();
            dirty = false;
            lastFound = currentFound;
            lastSecond = position / 1000;
            lastState = state;
            volumeVisible = showVolume;
        }
        ModuleCommon_frameEnd(screen);
    }
    TestControl_setDirectSurface(nullptr);
    TestControl_setDirectScanPending(false);
    return result;
}
