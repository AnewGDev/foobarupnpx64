#include <SDK/foobar2000.h>

#include "favorites.h"
#include "panel.h"
#include "settings.h"
#include "version.h"

#include <memory>
#include <optional>

DECLARE_COMPONENT_VERSION("MPD Favorites", FOO_MPD_VERSION,
                          "Sends favorites from foobar2000 to an MPD server and controls its playback.\n"
                          "https://github.com/AnewGDev/foobarupnpx64");
VALIDATE_COMPONENT_FILENAME("foo_mpd.dll");

namespace {

constexpr char dialog_title[] = "MPD Favorites";

std::string count_tracks(size_t n) { return std::to_string(n) + (n > 1 ? " tracks" : " track"); }

// Main thread only.
class StatusText {
public:
    // Shows a message in the status bar for a few seconds, and keeps it in the console.
    static void show(const std::string& message) {
        FB2K_console_formatter() << dialog_title << ": " << message.c_str();
        if (!s_override.is_valid() && !ui_control::get()->override_status_text_create(s_override)) return;
        s_override->override_text(message.c_str());
        s_timer = SetTimer(nullptr, s_timer, 5000, [](HWND, UINT, UINT_PTR, DWORD) { clear(); });
    }
    static void clear() {
        if (s_timer) KillTimer(nullptr, s_timer);
        s_timer = 0;
        s_override.release(); // reverts the text
    }

private:
    static inline service_ptr_t<ui_status_text_override> s_override;
    static inline UINT_PTR s_timer = 0;
};

// Core objects must be released before foobar2000 shuts down.
class Shutdown : public initquit {
    void on_quit() override { StatusText::clear(); }
};
initquit_factory_t<Shutdown> g_shutdown;

void show_error(const std::string& message) {
    popup_message::g_show(message.c_str(), dialog_title, popup_message::icon_error);
}

// Runs `work` in a worker thread with a connection to MPD, then `done` in the main thread if it succeeded.
template <typename Result>
void run(std::function<Result(mpd::Client&, const Settings&, const mpd::Progress&)> work,
         std::function<void(const Result&, const Settings&)> done) {
    const auto settings = Settings::load();
    if (settings.host.empty()) {
        show_error("Enter the MPD server address first, in Preferences > Tools > MPD Favorites.");
        return;
    }
    struct State {
        std::optional<Result> result;
        std::string error;
    };
    auto state = std::make_shared<State>();
    auto process = threaded_process_callback_lambda::create(
        [](auto) {},
        [=](threaded_process_status& status, abort_callback& abort) {
            try {
                mpd::Client client(settings.server(), [&abort] { return abort.is_aborting(); });
                state->result = work(client, settings, {
                    [&status](size_t n, size_t total) { status.set_progress(n, total); },
                    [&status] { status.set_item("MPD is updating its database..."); },
                });
            } catch (const std::exception& e) {
                state->error = e.what();
            }
        },
        [=](auto, bool aborted) {
            if (state->result) done(*state->result, settings);
            else if (!aborted) show_error(state->error);
        });
    threaded_process::g_run_modeless(process,
                                     threaded_process::flag_show_abort | threaded_process::flag_show_progress |
                                         threaded_process::flag_show_item |
                                         threaded_process::flag_show_delayed,
                                     core_api::get_main_window(), dialog_title);
}

std::vector<mpd::Track> describe(metadb_handle_list_cref items) {
    std::vector<mpd::Track> tracks;
    for (size_t i = 0; i < items.get_count(); ++i) {
        const auto& item = items[i];
        mpd::Track track;
        pfc::string8 path;
        // A chapter of a file with an embedded cuesheet isn't the file itself: those are matched by tags.
        if (item->get_subsong_index() == 0 && filesystem::g_get_native_path(item->get_path(), path)) track.path = path.c_str();

        const auto container = item->get_info_ref();
        const file_info& info = container->info();
        const auto tag = [&info](const char* name) -> std::string {
            const char* value = info.meta_get(name, 0);
            return value ? value : "";
        };
        track.artist = tag("artist");
        track.album = tag("album");
        track.title = tag("title");
        track.track_number = tag("tracknumber");

        pfc::string8 display;
        filesystem::g_get_display_path(item->get_path(), display);
        track.label = track.title.empty() ? display.c_str() : track.artist + " - " + track.title;
        tracks.push_back(std::move(track));
    }
    return tracks;
}

void show_report(const mpd::Report& report, std::string summary) {
    if (report.not_found.empty()) {
        StatusText::show(summary);
        return;
    }
    constexpr size_t max_listed = 20;
    summary += "\n\nNot found in MPD, or several songs match (" + count_tracks(report.not_found.size()) + "):\n";
    for (size_t i = 0; i < report.not_found.size() && i < max_listed; ++i) summary += "- " + report.not_found[i] + "\n";
    if (report.not_found.size() > max_listed) summary += "- ...\n";
    summary += "\nCheck the music folder in Preferences > Tools > MPD Favorites";
    summary += report.database_updated ? ". The MPD database has just been updated, but this didn't help."
                                       : ", and that the MPD database is up to date.";
    popup_message::g_show(summary.c_str(), dialog_title);
}

constexpr GUID make_guid(uint8_t id) {
    return {0x5b0d6b52, 0x3a7e, 0x4f0c, {0x9d, 0x61, 0x2c, 0x8e, 0x17, 0xa4, 0x90, id}};
}
constexpr GUID guid_context_group = make_guid(0x20), guid_main_group = make_guid(0x40);

struct ContextCommand {
    uint8_t id;
    const char* name;
    const char* description;
    mpd::Report (*work)(mpd::Client&, const std::vector<mpd::Track>&, const Settings&, const mpd::Progress&);
    std::string (*summary)(const mpd::Report&, const Settings&);
};

const ContextCommand context_commands[] = {
    {0x21, "Add to favorites", "Adds the tracks to the favorites playlist on the MPD server.",
     [](auto& client, auto& tracks, auto& s, auto& progress) {
         return mpd::add_favorites(client, tracks, s.music_folder, s.playlist, progress);
     },
     [](const mpd::Report& r, const Settings& s) {
         std::string text = "\"" + s.playlist + "\": " + count_tracks(r.done) + " added";
         if (r.unchanged) text += ", " + std::to_string(r.unchanged) + " already there";
         return text;
     }},
    {0x22, "Remove from favorites", "Removes the tracks from the favorites playlist on the MPD server.",
     [](auto& client, auto& tracks, auto& s, auto& progress) {
         return mpd::remove_favorites(client, tracks, s.music_folder, s.playlist, progress);
     },
     [](const mpd::Report& r, const Settings& s) { return "\"" + s.playlist + "\": " + count_tracks(r.done) + " removed"; }},
    {0x23, "Play on MPD (replaces the queue)", "Replaces the MPD queue with these tracks and starts playback.",
     [](auto& client, auto& tracks, auto& s, auto& progress) {
         return mpd::enqueue(client, tracks, s.music_folder, true, progress);
     },
     [](const mpd::Report& r, const Settings&) { return "Playing on MPD: " + count_tracks(r.done); }},
    {0x24, "Add to MPD queue", "Adds the tracks to the end of the MPD queue.",
     [](auto& client, auto& tracks, auto& s, auto& progress) {
         return mpd::enqueue(client, tracks, s.music_folder, false, progress);
     },
     [](const mpd::Report& r, const Settings&) { return "MPD queue: " + count_tracks(r.done) + " added"; }},
};

class ContextMenu : public contextmenu_item_simple {
public:
    GUID get_parent() override { return guid_context_group; }
    unsigned get_num_items() override { return static_cast<unsigned>(std::size(context_commands)); }
    void get_item_name(unsigned index, pfc::string_base& out) override { out = context_commands[index].name; }
    GUID get_item_guid(unsigned index) override { return make_guid(context_commands[index].id); }
    bool get_item_description(unsigned index, pfc::string_base& out) override {
        out = context_commands[index].description;
        return true;
    }
    void context_command(unsigned index, metadb_handle_list_cref items, const GUID&) override {
        const ContextCommand* command = &context_commands[index];
        run<mpd::Report>(
            [command, tracks = describe(items)](mpd::Client& client, const Settings& settings, const mpd::Progress& progress) {
                return command->work(client, tracks, settings, progress);
            },
            [command](const mpd::Report& report, const Settings& settings) {
                refresh_panels();
                show_report(report, command->summary(report, settings));
            });
    }
};

void import_favorites() {
    using Uris = std::vector<std::string>;
    run<Uris>(
        [](mpd::Client& client, const Settings& settings, const mpd::Progress&) {
            return mpd::list_favorites(client, settings.playlist);
        },
        [](const Uris& uris, const Settings& settings) {
            if (uris.empty()) StatusText::show("\"" + settings.playlist + "\" is empty on MPD");
            else open_in_playlist(uris, settings, {});
        });
}

struct MainCommand {
    uint8_t id;
    const char* name;
    const char* description;
    const char* mpd_command; // null: import_favorites()
};

constexpr MainCommand main_commands[] = {
    {0x41, "Open MPD favorites", "Copies the MPD favorites playlist to a foobar2000 playlist.", nullptr},
    {0x42, "Play / pause", "Pauses or resumes MPD playback.", ""},
    {0x43, "Stop", "Stops MPD playback.", "stop"},
    {0x44, "Previous track", "Goes to the previous track in the MPD queue.", "previous"},
    {0x45, "Next track", "Goes to the next track in the MPD queue.", "next"},
};

// "pause" does nothing while MPD is stopped, and "play" doesn't pause.
std::string toggle_command(mpd::Client& client) {
    for (const auto& [key, value] : client.command("status"))
        if (key == "state") return value == "play" ? "pause 1" : "play";
    return "play";
}

class MainMenu : public mainmenu_commands {
public:
    t_uint32 get_command_count() override { return static_cast<t_uint32>(std::size(main_commands)); }
    GUID get_command(t_uint32 index) override { return make_guid(main_commands[index].id); }
    void get_name(t_uint32 index, pfc::string_base& out) override { out = main_commands[index].name; }
    bool get_description(t_uint32 index, pfc::string_base& out) override {
        out = main_commands[index].description;
        return true;
    }
    GUID get_parent() override { return guid_main_group; }
    t_uint32 get_sort_priority() override { return sort_priority_base; }
    void execute(t_uint32 index, ctx_t) override {
        const std::string command = main_commands[index].mpd_command ? main_commands[index].mpd_command : "";
        if (!main_commands[index].mpd_command) {
            import_favorites();
            return;
        }
        run<bool>(
            [command](mpd::Client& client, const Settings&, const mpd::Progress&) {
                client.command(command.empty() ? toggle_command(client) : command);
                return true;
            },
            [](const bool&, const Settings&) {});
    }
};

contextmenu_group_popup_factory g_context_group(guid_context_group, contextmenu_groups::root, "MPD");
contextmenu_item_factory_t<ContextMenu> g_context_menu;
mainmenu_group_popup_factory g_main_group(guid_main_group, mainmenu_groups::playback, mainmenu_commands::sort_priority_last, "MPD");
mainmenu_commands_factory_t<MainMenu> g_main_menu;

} // namespace

void open_in_playlist(const std::vector<std::string>& uris, const Settings& settings, std::optional<size_t> play) {
    if (settings.music_folder.empty()) {
        show_error("To open the MPD favorites in foobar2000, enter the music folder in Preferences > Tools > MPD Favorites.");
        return;
    }
    std::vector<std::string> storage;
    for (const auto& uri : uris) storage.push_back(mpd::path_from_uri(uri, settings.music_folder));
    pfc::list_t<const char*> paths;
    for (const auto& path : storage) paths.add_item(path.c_str());
    pfc::string8 play_path;
    if (play) filesystem::g_get_canonical_path(storage[*play].c_str(), play_path);

    const std::string name = "MPD - " + settings.playlist;
    const size_t expected = uris.size();
    playlist_incoming_item_filter_v2::get()->process_locations_async(
        paths, playlist_incoming_item_filter_v2::op_flag_no_filter | playlist_incoming_item_filter_v2::op_flag_delay_ui, nullptr,
        nullptr, core_api::get_main_window(),
        process_locations_notify::create([name, expected, play_path](metadb_handle_list_cref items) {
            if (items.get_count() == 0) {
                show_error("None of the MPD favorites can be reached from Windows. Check the music folder in "
                           "Preferences > Tools > MPD Favorites.");
                return;
            }
            auto api = playlist_manager::get();
            const size_t playlist = api->find_or_create_playlist(name.c_str());
            if (playlist == SIZE_MAX) return;
            api->playlist_undo_backup(playlist);
            api->playlist_clear(playlist);
            api->playlist_insert_items(playlist, 0, items, pfc::bit_array_false());
            api->set_active_playlist(playlist);
            StatusText::show("MPD favorites opened: " + std::to_string(items.get_count()) + " of " + std::to_string(expected));
            if (play_path.is_empty()) return;
            for (size_t i = 0; i < items.get_count(); ++i) {
                if (metadb::path_compare(items[i]->get_path(), play_path) != 0) continue;
                api->playlist_set_focus_item(playlist, i);
                api->playlist_execute_default_action(playlist, i);
                return;
            }
            show_error("This track can't be reached from Windows.");
        }));
}
