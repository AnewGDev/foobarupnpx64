#include "favorites.h"

#include <algorithm>
#include <chrono>
#include <iterator>
#include <set>
#include <thread>
#include <cstdlib>
#include <unordered_set>

namespace mpd {
namespace {

char normalize(char c) {
    if (c == '/') return '\\';
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
}

std::string without_trailing_separator(std::string s) {
    while (!s.empty() && (s.back() == '\\' || s.back() == '/')) s.pop_back();
    return s;
}

std::string file_name(const std::string& path) {
    const auto pos = path.find_last_of("\\/");
    return pos == std::string::npos ? path : path.substr(pos + 1);
}

struct Match {
    std::string uri;
    int track = 0;
};

std::vector<Match> parse_songs(const Response& response) {
    std::vector<Match> songs;
    for (const auto& [key, value] : response) {
        if (key == "file") songs.push_back({value});
        else if (key == "Track" && !songs.empty()) songs.back().track = std::atoi(value.c_str());
    }
    return songs;
}

bool song_exists(Client& client, const std::string& uri) {
    try {
        for (const auto& [key, value] : client.command("lsinfo " + quote(uri)))
            if (key == "file" && value == uri) return true;
    } catch (const AckError& e) {
        if (e.code != AckError::no_exist) throw;
    }
    return false;
}

// Keeps only the songs that satisfy the predicate, unless none does.
template <typename Predicate>
void narrow(std::vector<Match>& songs, Predicate keep) {
    std::vector<Match> kept;
    std::copy_if(songs.begin(), songs.end(), std::back_inserter(kept), keep);
    if (!kept.empty()) songs = std::move(kept);
}

std::optional<std::string> find_by_tags(Client& client, const Track& track) {
    // A title alone is too weak to identify a track.
    if (track.title.empty() || (track.artist.empty() && track.album.empty())) return {};

    std::string filter = "((title == " + filter_quote(track.title) + ")";
    if (!track.artist.empty()) filter += " AND (artist == " + filter_quote(track.artist) + ")";
    if (!track.album.empty()) filter += " AND (album == " + filter_quote(track.album) + ")";
    auto songs = parse_songs(client.command("find " + quote(filter + ")")));

    if (songs.size() > 1 && !track.path.empty())
        narrow(songs, [name = file_name(track.path)](const Match& s) { return file_name(s.uri) == name; });
    if (const int number = std::atoi(track.track_number.c_str()); songs.size() > 1 && number > 0)
        narrow(songs, [number](const Match& s) { return s.track == number; });
    if (songs.size() != 1) return {};
    return songs.front().uri;
}

std::optional<int> database_update_job(Client& client) {
    for (const auto& [key, value] : client.command("status"))
        if (key == "updating_db") return std::atoi(value.c_str());
    return {};
}

// Makes MPD rescan the folders of the given URIs, or everything if one is empty, and waits until it is done.
// Returns false if MPD refuses, for example because the password doesn't grant the "control" permission.
bool update_database(Client& client, const std::vector<std::string>& uris) {
    constexpr size_t max_folders = 20; // MPD queues at most 32 updates
    std::set<std::string> targets;
    for (const auto& uri : uris) {
        const auto slash = uri.rfind('/');
        targets.insert(slash == std::string::npos ? uri : uri.substr(0, slash));
    }
    if (targets.count("") || targets.size() > max_folders) targets = {""};

    int last_job = 0;
    try {
        for (const auto& target : targets)
            for (const auto& [key, value] : client.command(target.empty() ? "update" : "update " + quote(target)))
                if (key == "updating_db") last_job = std::atoi(value.c_str());
    } catch (const AckError&) {
        return false;
    }
    // Jobs run in order, and "status" shows the current one.
    for (auto job = database_update_job(client); job && *job <= last_job; job = database_update_job(client))
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    return true;
}

std::vector<std::string> resolve_all(Client& client, const std::vector<Track>& tracks, const std::string& music_folder,
                                     bool update_if_missing, Report& report, const Progress& progress) {
    std::vector<std::optional<std::string>> found(tracks.size());
    std::vector<size_t> missing;
    for (size_t i = 0; i < tracks.size(); ++i) {
        if (progress.on_track) progress.on_track(i, tracks.size());
        found[i] = resolve(client, tracks[i], music_folder);
        if (!found[i]) missing.push_back(i);
    }

    if (update_if_missing && !missing.empty()) {
        std::vector<std::string> paths;
        for (const size_t i : missing) paths.push_back(uri_from_path(tracks[i].path, music_folder).value_or(""));
        if (progress.on_database_update) progress.on_database_update();
        report.database_updated = update_database(client, paths);
        if (report.database_updated)
            for (const size_t i : missing) found[i] = resolve(client, tracks[i], music_folder);
    }

    std::vector<std::string> uris;
    for (size_t i = 0; i < tracks.size(); ++i) {
        if (found[i]) uris.push_back(std::move(*found[i]));
        else report.not_found.push_back(tracks[i].label);
    }
    return uris;
}

} // namespace

std::optional<std::string> uri_from_path(const std::string& path, const std::string& music_folder) {
    const std::string root = without_trailing_separator(music_folder);
    if (root.empty() || path.size() <= root.size() + 1) return {};
    for (size_t i = 0; i < root.size(); ++i)
        if (normalize(path[i]) != normalize(root[i])) return {};
    if (normalize(path[root.size()]) != '\\') return {};
    std::string uri = path.substr(root.size() + 1);
    std::replace(uri.begin(), uri.end(), '\\', '/');
    return uri;
}

std::string path_from_uri(const std::string& uri, const std::string& music_folder) {
    if (uri.find("://") != std::string::npos) return uri; // web radio
    std::string path = uri;
    std::replace(path.begin(), path.end(), '/', '\\');
    return without_trailing_separator(music_folder) + "\\" + path;
}

std::optional<std::string> resolve(Client& client, const Track& track, const std::string& music_folder) {
    if (const auto uri = uri_from_path(track.path, music_folder); uri && song_exists(client, *uri)) return uri;
    return find_by_tags(client, track);
}

std::vector<std::string> list_favorites(Client& client, const std::string& playlist) {
    std::vector<std::string> uris;
    try {
        for (const auto& [key, value] : client.command("listplaylist " + quote(playlist)))
            if (key == "file") uris.push_back(value);
    } catch (const AckError& e) {
        if (e.code != AckError::no_exist) throw;
    }
    return uris;
}

std::vector<Song> list_favorite_songs(Client& client, const std::string& playlist) {
    std::vector<Song> songs;
    try {
        for (const auto& [key, value] : client.command("listplaylistinfo " + quote(playlist))) {
            if (key == "file") {
                songs.push_back({value, "", "", ""});
                continue;
            }
            if (songs.empty()) continue;
            Song& song = songs.back();
            if (key == "Artist") song.artist += (song.artist.empty() ? "" : ", ") + value;
            else if (key == "Album") song.album = value;
            else if (key == "Title") song.title = value;
        }
    } catch (const AckError& e) {
        if (e.code != AckError::no_exist) throw;
    }
    for (Song& song : songs)
        if (song.title.empty()) song.title = file_name(song.uri);
    return songs;
}

Report add_favorites(Client& client, const std::vector<Track>& tracks, const std::string& music_folder,
                     const std::string& playlist, const Progress& progress) {
    Report report;
    const auto uris = resolve_all(client, tracks, music_folder, true, report, progress);
    const auto existing = list_favorites(client, playlist);
    std::unordered_set<std::string> known(existing.begin(), existing.end());

    std::vector<std::string> commands;
    for (const auto& uri : uris) {
        if (known.insert(uri).second) commands.push_back("playlistadd " + quote(playlist) + " " + quote(uri));
        else ++report.unchanged;
    }
    client.command_list(commands);
    report.done = commands.size();
    return report;
}

Report remove_favorites(Client& client, const std::vector<Track>& tracks, const std::string& music_folder,
                        const std::string& playlist, const Progress& progress) {
    Report report;
    const auto uris = resolve_all(client, tracks, music_folder, false, report, progress);
    const std::unordered_set<std::string> wanted(uris.begin(), uris.end());
    const auto existing = list_favorites(client, playlist);

    // From the end, so that the positions still to delete don't shift.
    std::vector<std::string> commands;
    std::unordered_set<std::string> removed;
    for (size_t i = existing.size(); i-- > 0;) {
        if (!wanted.count(existing[i])) continue;
        commands.push_back("playlistdelete " + quote(playlist) + " " + std::to_string(i));
        removed.insert(existing[i]);
    }
    client.command_list(commands);
    report.done = removed.size();
    report.unchanged = wanted.size() - removed.size();
    return report;
}

Report enqueue(Client& client, const std::vector<Track>& tracks, const std::string& music_folder, bool replace,
               const Progress& progress) {
    Report report;
    const auto uris = resolve_all(client, tracks, music_folder, true, report, progress);
    if (uris.empty()) return report; // don't clear the queue for nothing

    std::vector<std::string> commands;
    if (replace) commands.push_back("clear");
    for (const auto& uri : uris) commands.push_back("add " + quote(uri));
    if (replace) commands.push_back("play 0");
    client.command_list(commands);
    report.done = uris.size();
    return report;
}

std::string test_server(Client& client, const std::string& playlist) {
    std::unordered_set<std::string> allowed;
    for (const auto& [key, value] : client.command("commands"))
        if (key == "command") allowed.insert(value);
    for (const char* needed : {"lsinfo", "find", "listplaylist", "playlistadd", "playlistdelete", "add", "clear", "play"})
        if (!allowed.count(needed))
            throw Error(std::string("MPD doesn't allow the \"") + needed + "\" command: check the password and permissions");

    std::string songs = "0";
    for (const auto& [key, value] : client.command("stats"))
        if (key == "songs") songs = value;
    // Fails if playlist_directory isn't set in mpd.conf.
    client.command("listplaylists");
    return "Connected to MPD " + client.version() + ": " + songs + " songs, " +
           std::to_string(list_favorites(client, playlist).size()) + " in \"" + playlist + "\".";
}

} // namespace mpd
