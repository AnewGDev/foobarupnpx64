#include <SDK/foobar2000.h>
#include <SDK/coreDarkMode.h>

#include "favorites.h"
#include "panel.h"
#include "resource.h"
#include "settings.h"


namespace {

cfg_string cfg_host({0x5b0d6b52, 0x3a7e, 0x4f0c, {0x9d, 0x61, 0x2c, 0x8e, 0x17, 0xa4, 0x90, 0x01}}, "");
cfg_int cfg_port({0x5b0d6b52, 0x3a7e, 0x4f0c, {0x9d, 0x61, 0x2c, 0x8e, 0x17, 0xa4, 0x90, 0x02}}, 6600);
cfg_string cfg_password({0x5b0d6b52, 0x3a7e, 0x4f0c, {0x9d, 0x61, 0x2c, 0x8e, 0x17, 0xa4, 0x90, 0x03}}, "");
cfg_string cfg_playlist({0x5b0d6b52, 0x3a7e, 0x4f0c, {0x9d, 0x61, 0x2c, 0x8e, 0x17, 0xa4, 0x90, 0x04}}, "Favoris");
cfg_string cfg_folder({0x5b0d6b52, 0x3a7e, 0x4f0c, {0x9d, 0x61, 0x2c, 0x8e, 0x17, 0xa4, 0x90, 0x05}}, "");

} // namespace

Settings Settings::load() {
    Settings s;
    s.host = cfg_host.get().c_str();
    s.port = static_cast<uint16_t>(cfg_port.get());
    s.password = cfg_password.get().c_str();
    s.playlist = cfg_playlist.get().c_str();
    s.music_folder = cfg_folder.get().c_str();
    return s;
}

void Settings::save() const {
    cfg_host = host.c_str();
    cfg_port = port;
    cfg_password = password.c_str();
    cfg_playlist = playlist.c_str();
    cfg_folder = music_folder.c_str();
}

namespace {

class PreferencesPage : public preferences_page_instance {
public:
    PreferencesPage(HWND parent, preferences_page_callback::ptr callback) : m_callback(callback) {
        CreateDialogParam(core_api::get_my_instance(), MAKEINTRESOURCE(IDD_PREFERENCES), parent, dialog_proc,
                          reinterpret_cast<LPARAM>(this));
        if (!m_wnd) throw exception_win32(GetLastError());
    }

    t_uint32 get_state() override {
        t_uint32 state = preferences_state::resettable | preferences_state::dark_mode_supported;
        if (m_wnd && !(read() == Settings::load())) state |= preferences_state::changed;
        return state;
    }
    fb2k::hwnd_t get_wnd() override { return m_wnd; }
    void apply() override {
        read().save();
        refresh_panels();
        show(Settings::load());
        m_callback->on_state_changed();
    }
    void reset() override {
        show({});
        m_callback->on_state_changed();
    }

private:
    static INT_PTR CALLBACK dialog_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_INITDIALOG) {
            SetWindowLongPtr(wnd, DWLP_USER, lp);
            reinterpret_cast<PreferencesPage*>(lp)->on_init(wnd);
            return FALSE;
        }
        // The host destroys the window before it releases the last reference to this object.
        auto* self = reinterpret_cast<PreferencesPage*>(GetWindowLongPtr(wnd, DWLP_USER));
        if (!self) return FALSE;
        if (msg == WM_COMMAND) {
            if (HIWORD(wp) == EN_CHANGE && !self->m_updating) self->m_callback->on_state_changed();
            if (LOWORD(wp) == IDC_TEST && HIWORD(wp) == BN_CLICKED) self->test();
            return TRUE;
        }
        if (msg == WM_DESTROY) {
            self->m_wnd = nullptr;
            SetWindowLongPtr(wnd, DWLP_USER, 0);
        }
        return FALSE;
    }

    void on_init(HWND wnd) {
        m_wnd = wnd;
        show(Settings::load());
        m_dark.AddDialogWithControls(wnd);
    }

    std::string text(int id) const {
        pfc::string8 out;
        uGetDlgItemText(m_wnd, id, out);
        out.skip_trailing_chars(" ");
        return out.c_str();
    }

    Settings read() const {
        Settings s;
        s.host = text(IDC_HOST);
        const UINT port = GetDlgItemInt(m_wnd, IDC_PORT, nullptr, FALSE);
        if (port >= 1 && port <= 65535) s.port = static_cast<uint16_t>(port);
        pfc::string8 password; // spaces may be part of it
        uGetDlgItemText(m_wnd, IDC_PASSWORD, password);
        s.password = password.c_str();
        if (auto playlist = text(IDC_PLAYLIST); !playlist.empty()) s.playlist = std::move(playlist);
        s.music_folder = text(IDC_FOLDER);
        return s;
    }

    void show(const Settings& s) {
        m_updating = true;
        uSetDlgItemText(m_wnd, IDC_HOST, s.host.c_str());
        SetDlgItemInt(m_wnd, IDC_PORT, s.port, FALSE);
        uSetDlgItemText(m_wnd, IDC_PASSWORD, s.password.c_str());
        uSetDlgItemText(m_wnd, IDC_PLAYLIST, s.playlist.c_str());
        uSetDlgItemText(m_wnd, IDC_FOLDER, s.music_folder.c_str());
        m_updating = false;
    }

    void test() {
        EnableWindow(GetDlgItem(m_wnd, IDC_TEST), FALSE);
        uSetDlgItemText(m_wnd, IDC_TEST_RESULT, "Connecting...");
        // `self` keeps this object alive. It is moved to the main thread, where it must be destroyed.
        fb2k::splitTask([self = service_ptr_t<PreferencesPage>(this), settings = read()]() mutable {
            std::string result;
            try {
                mpd::Client client(settings.server(), [] { return fb2k::mainAborter().is_aborting(); });
                result = mpd::test_server(client, settings.playlist);
            } catch (const std::exception& e) {
                result = e.what();
            }
            fb2k::inMainThread([self = std::move(self), result] {
                if (!self->m_wnd) return;
                uSetDlgItemText(self->m_wnd, IDC_TEST_RESULT, result.c_str());
                EnableWindow(GetDlgItem(self->m_wnd, IDC_TEST), TRUE);
            });
        });
    }

    const preferences_page_callback::ptr m_callback;
    fb2k::CCoreDarkModeHooks m_dark;
    HWND m_wnd = nullptr;
    bool m_updating = false;
};

class PreferencesPageEntry : public preferences_page_v3 {
public:
    const char* get_name() override { return "MPD Favorites"; }
    GUID get_guid() override { return {0x5b0d6b52, 0x3a7e, 0x4f0c, {0x9d, 0x61, 0x2c, 0x8e, 0x17, 0xa4, 0x90, 0x10}}; }
    GUID get_parent_guid() override { return guid_tools; }
    preferences_page_instance::ptr instantiate(fb2k::hwnd_t parent, preferences_page_callback::ptr callback) override {
        return fb2k::service_new<PreferencesPage>(parent, callback);
    }
};

preferences_page_factory_t<PreferencesPageEntry> g_preferences;

} // namespace
