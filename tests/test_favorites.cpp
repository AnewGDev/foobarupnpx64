// Runs against the MPD started by tests/run.sh.
#include "../src/favorites.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>

using namespace mpd;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::cerr << __FILE__ << ":" << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

template <typename E, typename F> static bool throws(F f) {
    try { f(); } catch (const E&) { return true; }
    return false;
}

int main() {
    // Path mapping
    CHECK(uri_from_path("\\\\PI\\Music\\A\\é.flac", "\\\\pi\\music\\") == "A/é.flac");
    CHECK(uri_from_path("Z:\\A\\b.flac", "z:\\") == "A/b.flac");
    CHECK(!uri_from_path("\\\\pi\\music2\\b.flac", "\\\\pi\\music"));
    CHECK(!uri_from_path("C:\\b.flac", ""));
    CHECK(path_from_uri("A/é.flac", "Z:\\") == "Z:\\A\\é.flac");
    CHECK(path_from_uri("http://x/y", "Z:\\") == "http://x/y");
    CHECK(throws<Error>([] { quote("a\nclear"); }));

    ServerConfig config;
    config.host = "127.0.0.1";
    config.port = static_cast<uint16_t>(std::atoi(std::getenv("TEST_MPD_PORT")));
    {
        Client readonly(config);
        CHECK(throws<Error>([&] { test_server(readonly, "Favoris"); }));
        auto bad = config;
        bad.password = "wrong";
        CHECK(throws<AckError>([&] { Client c(bad); }));
        bad = config;
        bad.port = 1;
        CHECK(throws<Error>([&] { Client c(bad); }));
        CHECK(throws<Aborted>([&] { Client c(config, [] { return true; }); c.command("ping"); c.command("idle"); }));
    }
    config.password = "secret";
    Client client(config);
    const std::string root = "\\\\pi\\music", list = "Favoris d'\"été\"";

    const std::string dir = "Été & Co/Album/";
    const Track by_path{root + "\\Été & Co\\Album\\01 - Piste 1's.flac", "", "", "", "", "1"};
    const Track by_tags{"", "Artiste \"É\"", "L'album", "Piste 2", "02", "2"};
    const Track wrong_path{"D:\\copie\\x.flac", "Artiste \"É\"", "L'album", "Piste 3", "3", "3"};
    const Track duplicate{"", "Artiste \"É\"", "Doublons", "Même titre", "2", "dup 2"};
    const Track ambiguous{"", "Artiste \"É\"", "Doublons", "Même titre", "", "dup ?"};
    const Track missing{root + "\\absent.flac", "X", "Y", "Z", "1", "absent"};
    const Track folder{root + "\\Été & Co\\Album", "", "", "", "", "folder"};

    auto r = add_favorites(client, {by_path, by_tags, wrong_path, by_path, missing, folder}, root, list);
    CHECK(r.done == 3 && r.unchanged == 1);
    CHECK((r.not_found == std::vector<std::string>{"absent", "folder"}));
    CHECK((list_favorites(client, list) ==
           std::vector<std::string>{dir + "01 - Piste 1's.flac", dir + "02 - Piste 2's.flac", dir + "03 - Piste 3's.flac"}));

    r = add_favorites(client, {duplicate, ambiguous}, root, list);
    CHECK(r.done == 1 && r.not_found.size() == 1);
    CHECK(list_favorites(client, list).back() == "Doublons/b.flac");

    r = remove_favorites(client, {by_path, wrong_path, missing}, root, list);
    CHECK(r.done == 2 && r.unchanged == 0 && r.not_found.size() == 1);
    CHECK((list_favorites(client, list) == std::vector<std::string>{dir + "02 - Piste 2's.flac", "Doublons/b.flac"}));
    r = remove_favorites(client, {by_path}, root, list);
    CHECK(r.done == 0 && r.unchanged == 1);
    CHECK(list_favorites(client, "inexistante").empty());
    CHECK((list_favorite_songs(client, list) ==
           std::vector<Song>{{dir + "02 - Piste 2's.flac", "Artiste \"É\"", "L'album", "Piste 2"},
                             {"Doublons/b.flac", "Artiste \"É\"", "Doublons", "Même titre"}}));
    CHECK(list_favorite_songs(client, "inexistante").empty());

    CHECK(enqueue(client, {by_path, by_tags}, root, true).done == 2);
    CHECK(enqueue(client, {wrong_path}, root, false).done == 1);
    CHECK(enqueue(client, {missing}, root, true).done == 0); // the queue must survive
    std::string state, length;
    for (const auto& [k, v] : client.command("status")) {
        if (k == "state") state = v;
        if (k == "playlistlength") length = v;
    }
    CHECK(state == "play" && length == "3");

    // Files added since the last database update
    namespace fs = std::filesystem;
    const fs::path music = std::getenv("TEST_MUSIC"), incoming = std::getenv("TEST_NEW");
    const Track new_nested{root + "\\Nouveau\\CD 1\\a.flac", "", "", "", "", "a"};
    const Track new_at_root{root + "\\b.flac", "", "", "", "", "b"};
    const Track new_by_tags{"", "Artiste \"É\"", "Nouveau", "Nouveau C", "3", "c"};
    fs::create_directories(music / "Nouveau/CD 1");
    fs::rename(incoming / "a.flac", music / "Nouveau/CD 1/a.flac");

    Client readonly({"127.0.0.1", config.port, ""});
    CHECK(throws<AckError>([&] { readonly.command("update"); }));
    r = remove_favorites(client, {new_nested}, root, list);
    CHECK(!r.database_updated && r.not_found.size() == 1);

    int updates = 0;
    const Progress progress{{}, [&] { ++updates; }};
    r = add_favorites(client, {by_path}, root, list, progress);
    CHECK(r.done == 1 && !r.database_updated && updates == 0);
    r = add_favorites(client, {new_nested, wrong_path}, root, list, progress);
    CHECK(r.done == 2 && r.not_found.empty() && r.database_updated && updates == 1);
    CHECK(list_favorites(client, list)[3] == "Nouveau/CD 1/a.flac"); // the order of the tracks is kept

    fs::rename(incoming / "b.flac", music / "b.flac");
    r = add_favorites(client, {new_at_root}, root, list, progress);
    CHECK(r.done == 1 && list_favorites(client, list).back() == "b.flac");
    fs::rename(incoming / "c.flac", music / "Nouveau/c.flac");
    r = enqueue(client, {new_by_tags, missing}, root, false, progress);
    CHECK(r.done == 1 && r.not_found.size() == 1 && r.database_updated);

    // Large enough to be split into several command lists
    const std::vector<std::string> many(12000, "add " + quote(dir + "01 - Piste 1's.flac"));
    client.command("clear");
    client.command_list(many);
    for (const auto& [k, v] : client.command("status"))
        if (k == "playlistlength") CHECK(v == "12000");
    client.command("clear");

    std::cout << test_server(client, list) << "\n";
    client.command("rm " + quote(list));
    if (!failures) std::cout << "OK\n";
    return failures != 0;
}
