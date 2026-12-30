#pragma once
// What the component does with MPD, independent of foobar2000.

#include "mpd_client.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace mpd {

// A track as foobar2000 knows it. All strings are UTF-8.
struct Track {
    std::string path; // Windows path, or empty if the track isn't one whole local/network file
    std::string artist, album, title, track_number;
    std::string label; // shown to the user
};

struct Report {
    size_t done = 0;      // tracks added, removed or queued
    size_t unchanged = 0; // already in the favourites, or not in them when removing
    std::vector<std::string> not_found; // labels of tracks that MPD doesn't have
    bool database_updated = false;      // MPD rescanned its files because tracks were missing
};

struct Progress {
    std::function<void(size_t done, size_t total)> on_track;
    std::function<void()> on_database_update; // may be followed by a long wait
};

// "\\pi\music\A\b.flac" with folder "\\pi\music" gives "A/b.flac". Empty if the path is outside the folder.
std::optional<std::string> uri_from_path(const std::string& path, const std::string& music_folder);
std::string path_from_uri(const std::string& uri, const std::string& music_folder);

// Finds the MPD URI of a track: by its path, else by its tags if exactly one song matches.
std::optional<std::string> resolve(Client& client, const Track& track, const std::string& music_folder);

// Tracks missing from MPD's database are looked up again after asking MPD to update it.
Report add_favorites(Client&, const std::vector<Track>&, const std::string& music_folder, const std::string& playlist, const Progress& = {});
Report remove_favorites(Client&, const std::vector<Track>&, const std::string& music_folder, const std::string& playlist, const Progress& = {});
// Adds to MPD's queue. With `replace`, the queue is cleared first and playback starts.
Report enqueue(Client&, const std::vector<Track>&, const std::string& music_folder, bool replace, const Progress& = {});
// URIs in the stored playlist; empty if it doesn't exist yet.
std::vector<std::string> list_favorites(Client&, const std::string& playlist);

struct Song {
    std::string uri, artist, album, title;
    bool operator==(const Song&) const = default;
};
// Same, with the tags that MPD knows. The title falls back to the file name.
std::vector<Song> list_favorite_songs(Client&, const std::string& playlist);

// Checks that everything the component needs works, and describes the server.
std::string test_server(Client&, const std::string& playlist);

} // namespace mpd
