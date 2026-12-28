#include "favorites.h"

#include <algorithm>
#include <iterator>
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

struct Song {
    std::string uri;
    int track = 0;
};

std::vector<Song> parse_songs(const Response& response) {
    std::vector<Song> songs;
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
void narrow(std::vector<Song>& songs, Predicate keep) {
    std::vector<Song> kept;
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
        narrow(songs, [name = file_name(track.path)](const Song& s) { return file_name(s.uri) == name; });
    if (const int number = std::atoi(track.track_number.c_str()); songs.size() > 1 && number > 0)
        narrow(songs, [number](const Song& s) { return s.track == number; });
    if (songs.size() != 1) return {};
    return songs.front().uri;
}

std::vector<std::string> resolve_all(Client& client, const std::vector<Track>& tracks, const std::string& music_folder,
                                     Report& report, const Progress& progress) {
    std::vector<std::string> uris;
    for (size_t i = 0; i < tracks.size(); ++i) {
        if (progress) progress(i, tracks.size());
        if (auto uri = resolve(client, tracks[i], music_folder)) uris.push_back(std::move(*uri));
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

Report add_favorites(Client& client, const std::vector<Track>& tracks, const std::string& music_folder,
                     const std::string& playlist, const Progress& progress) {
    Report report;
    const auto uris = resolve_all(client, tracks, music_folder, report, progress);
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
    const auto uris = resolve_all(client, tracks, music_folder, report, progress);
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
    const auto uris = resolve_all(client, tracks, music_folder, report, progress);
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
            throw Error(std::string("MPD n'autorise pas la commande « ") + needed + " » : vérifiez le mot de passe et les permissions");

    std::string songs = "0";
    for (const auto& [key, value] : client.command("stats"))
        if (key == "songs") songs = value;
    // Fails if playlist_directory isn't set in mpd.conf.
    client.command("listplaylists");
    return "Connecté à MPD " + client.version() + " : " + songs + " morceaux, " +
           std::to_string(list_favorites(client, playlist).size()) + " dans « " + playlist + " ».";
}

} // namespace mpd
