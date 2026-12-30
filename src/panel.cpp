#include <SDK/foobar2000.h>
#include <SDK/coreDarkMode.h>

#include "favorites.h"
#include "panel.h"

#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>
#include <iterator>

namespace {

constexpr GUID guid_panel = {0x5b0d6b52, 0x3a7e, 0x4f0c, {0x9d, 0x61, 0x2c, 0x8e, 0x17, 0xa4, 0x90, 0x50}};
constexpr wchar_t window_class[] = L"foo_mpd_favorites";
constexpr UINT msg_first_load = WM_APP;
constexpr UINT_PTR refresh_timer = 1;
constexpr UINT refresh_interval_ms = 30000;
constexpr int list_id = 100;

struct Column {
    const wchar_t* name;
    std::string mpd::Song::*field;
    int width_percent;
};
constexpr Column columns[] = {
    {L"Title", &mpd::Song::title, 40},
    {L"Artist", &mpd::Song::artist, 30},
    {L"Album", &mpd::Song::album, 30},
};

class Panel;
std::vector<Panel*> g_panels;

class Panel : public ui_element_instance, private message_filter_impl_base {
public:
    Panel(HWND parent, ui_element_instance_callback_ptr callback) : m_callback(callback) {
        static const ATOM registered = [] {
            WNDCLASSEX wc = {sizeof(wc)};
            wc.lpfnWndProc = window_proc;
            wc.hInstance = core_api::get_my_instance();
            wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
            wc.lpszClassName = window_class;
            return RegisterClassEx(&wc);
        }();
        if (!registered) throw exception_win32(GetLastError());
        CreateWindowEx(WS_EX_CONTROLPARENT, window_class, L"", WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 0, 0, parent,
                       nullptr, core_api::get_my_instance(), this);
        if (!m_wnd) throw exception_win32(GetLastError());
        g_panels.push_back(this);
    }
    ~Panel() {
        std::erase(g_panels, this);
        if (m_wnd) DestroyWindow(m_wnd);
    }

    fb2k::hwnd_t get_wnd() override { return m_wnd; }
    void set_configuration(ui_element_config::ptr) override {}
    ui_element_config::ptr get_configuration() override { return ui_element_config::g_create_empty(guid_panel); }
    GUID get_guid() override { return guid_panel; }
    GUID get_subclass() override { return ui_element_subclass_media_library_viewers; }
    void set_default_focus() override { SetFocus(list()); }
    void notify(const GUID& what, t_size param, const void*, t_size) override {
        if (what == ui_element_notify_visibility_changed && param != 0) reload();
        if (what == ui_element_notify_font_changed) update_font();
        if (what == ui_element_notify_colors_changed && m_wnd) InvalidateRect(m_wnd, nullptr, TRUE);
    }

    void reload() {
        if (!m_wnd) return;
        if (m_loading) {
            m_reload_again = true;
            return;
        }
        const auto settings = Settings::load();
        if (settings.host.empty()) {
            show({}, "Set the MPD server address in Preferences > Tools > MPD Favorites.");
            return;
        }
        m_loading = true;
        // `self` keeps this object alive. It is moved to the main thread, where it must be destroyed.
        fb2k::splitTask([self = service_ptr_t<Panel>(this), settings]() mutable {
            std::optional<std::vector<mpd::Song>> songs;
            std::string message;
            try {
                mpd::Client client(settings.server(), [] { return fb2k::mainAborter().is_aborting(); });
                songs = mpd::list_favorite_songs(client, settings.playlist);
                if (songs->empty()) message = "\"" + settings.playlist + "\" is empty on MPD.";
            } catch (const std::exception& e) {
                message = e.what();
            }
            fb2k::inMainThread([self = std::move(self), songs, message] { self->on_loaded(songs, message); });
        });
    }

private:
    static LRESULT CALLBACK window_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            auto* self = static_cast<Panel*>(reinterpret_cast<CREATESTRUCT*>(lp)->lpCreateParams);
            self->m_wnd = wnd;
            SetWindowLongPtr(wnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        auto* self = reinterpret_cast<Panel*>(GetWindowLongPtr(wnd, GWLP_USERDATA));
        if (!self) return DefWindowProc(wnd, msg, wp, lp);
        if (msg == WM_NCDESTROY) {
            SetWindowLongPtr(wnd, GWLP_USERDATA, 0);
            self->m_wnd = nullptr;
            return DefWindowProc(wnd, msg, wp, lp);
        }
        return self->on_message(msg, wp, lp);
    }

    LRESULT on_message(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
        case WM_CREATE:
            create_list();
            SetTimer(m_wnd, refresh_timer, refresh_interval_ms, nullptr);
            PostMessage(m_wnd, msg_first_load, 0, 0); // the constructor can't hand out references to this object yet
            return 0;
        case msg_first_load:
            reload();
            return 0;
        case WM_TIMER:
            if (wp == refresh_timer && IsWindowVisible(m_wnd)) reload();
            return 0;
        case WM_SIZE:
            layout();
            return 0;
        case WM_SETFOCUS:
            SetFocus(list());
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            paint();
            return 0;
        case WM_NOTIFY:
            if (reinterpret_cast<NMHDR*>(lp)->idFrom == list_id) return on_list_notify(reinterpret_cast<NMHDR*>(lp));
            break;
        case WM_CONTEXTMENU:
            if (m_callback->is_edit_mode_enabled()) break; // the host shows its own menu
            context_menu({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
            return 0;
        }
        return DefWindowProc(m_wnd, msg, wp, lp);
    }

    // Enter would otherwise be handled as in a dialog box, and never reach the list.
    bool pretranslate_message(MSG* msg) override {
        if (!m_wnd || msg->message != WM_KEYDOWN || msg->wParam != VK_RETURN || msg->hwnd != list()) return false;
        play(ListView_GetNextItem(list(), -1, LVNI_SELECTED));
        return true;
    }

    // The dark mode code of foobar2000 may replace the control, so its handle isn't kept.
    HWND list() const { return GetDlgItem(m_wnd, list_id); }

    void create_list() {
        CreateWindowEx(0, WC_LISTVIEW, L"", WS_CHILD | WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER, 0,
                       0, 0, 0, m_wnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(list_id)), core_api::get_my_instance(), nullptr);
        m_dark.AddControls(m_wnd);
        update_font(); // after AddControls(), which sets its own font when it replaces the control
        ListView_SetExtendedListViewStyle(list(), LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        for (int i = 0; i < static_cast<int>(std::size(columns)); ++i) {
            LVCOLUMN column = {};
            column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
            column.pszText = const_cast<wchar_t*>(columns[i].name);
            column.cx = 100;
            column.iSubItem = i;
            ListView_InsertColumn(list(), i, &column);
        }
    }

    void update_font() {
        if (!m_wnd) return;
        const auto font = reinterpret_cast<WPARAM>(m_callback->query_font_ex(ui_font_lists));
        SendMessage(list(), WM_SETFONT, font, TRUE);
        SendMessage(ListView_GetHeader(list()), WM_SETFONT, font, TRUE); // the dark mode list doesn't pass it on
        layout();
    }

    void layout() {
        RECT rc;
        GetClientRect(m_wnd, &rc);
        SetWindowPos(list(), nullptr, 0, 0, rc.right, rc.bottom, SWP_NOZORDER | SWP_NOACTIVATE);
        const int width = rc.right - GetSystemMetrics(SM_CXVSCROLL);
        for (int i = 0; width > 0 && i < static_cast<int>(std::size(columns)); ++i)
            ListView_SetColumnWidth(list(), i, width * columns[i].width_percent / 100);
        InvalidateRect(m_wnd, nullptr, TRUE);
    }

    // Draws the message that replaces the list when there is nothing to list.
    void paint() {
        PAINTSTRUCT ps;
        const HDC dc = BeginPaint(m_wnd, &ps);
        RECT rc;
        GetClientRect(m_wnd, &rc);
        SetDCBrushColor(dc, m_callback->query_std_color(ui_color_background));
        FillRect(dc, &rc, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        const HGDIOBJ old_font = SelectObject(dc, m_callback->query_font_ex(ui_font_default));
        SetTextColor(dc, m_callback->query_std_color(ui_color_text));
        SetBkMode(dc, TRANSPARENT);
        InflateRect(&rc, -8, -8);
        DrawText(dc, pfc::stringcvt::string_wide_from_utf8(m_message.c_str()), -1, &rc, DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(dc, old_font);
        EndPaint(m_wnd, &ps);
    }

    void on_loaded(const std::optional<std::vector<mpd::Song>>& songs, const std::string& message) {
        m_loading = false;
        if (!m_wnd) return;
        if (songs) show(*songs, message);
        else if (m_songs.empty()) show({}, message); // after a network error, keep showing the last known list
        if (std::exchange(m_reload_again, false)) reload();
    }

    void show(const std::vector<mpd::Song>& songs, const std::string& message) {
        if (m_message != message) {
            m_message = message;
            InvalidateRect(m_wnd, nullptr, TRUE);
        }
        if (m_songs != songs) {
            m_songs = songs;
            ListView_SetItemState(list(), -1, 0, LVIS_SELECTED);
            ListView_SetItemCountEx(list(), static_cast<int>(m_songs.size()), 0);
            InvalidateRect(list(), nullptr, TRUE);
        }
        ShowWindow(list(), m_songs.empty() ? SW_HIDE : SW_SHOWNA);
    }

    LRESULT on_list_notify(NMHDR* header) {
        switch (header->code) {
        case LVN_GETDISPINFO: {
            LVITEM& item = reinterpret_cast<NMLVDISPINFO*>(header)->item;
            if (!(item.mask & LVIF_TEXT)) return 0;
            m_cell = L"";
            if (static_cast<size_t>(item.iItem) < m_songs.size() && static_cast<size_t>(item.iSubItem) < std::size(columns))
                m_cell = pfc::stringcvt::string_wide_from_utf8((m_songs[item.iItem].*columns[item.iSubItem].field).c_str()).get_ptr();
            item.pszText = m_cell.data();
            return 0;
        }
        case NM_DBLCLK:
            play(reinterpret_cast<NMITEMACTIVATE*>(header)->iItem);
            return 0;
        case LVN_KEYDOWN:
            if (reinterpret_cast<NMLVKEYDOWN*>(header)->wVKey == VK_F5) reload();
            return 0;
        }
        return 0;
    }

    void play(int index) {
        if (index < 0 || static_cast<size_t>(index) >= m_songs.size()) return;
        std::vector<std::string> uris;
        for (const auto& song : m_songs) uris.push_back(song.uri);
        open_in_playlist(uris, Settings::load(), static_cast<size_t>(index));
    }

    void context_menu(POINT point) {
        const HWND wnd_list = list();
        if (point.x == -1 && point.y == -1) { // opened with the keyboard
            point = {8, 8};
            ClientToScreen(m_wnd, &point);
        }
        const int first = ListView_GetNextItem(wnd_list, -1, LVNI_SELECTED);
        metadb_handle_list items;
        if (const auto folder = Settings::load().music_folder; !folder.empty()) {
            for (int i = first; i >= 0 && static_cast<size_t>(i) < m_songs.size(); i = ListView_GetNextItem(wnd_list, i, LVNI_SELECTED)) {
                pfc::string8 path;
                filesystem::g_get_canonical_path(mpd::path_from_uri(m_songs[i].uri, folder).c_str(), path);
                items.add_item(metadb::get()->handle_create(path, 0));
            }
        }

        enum { id_play = 1, id_refresh, id_items };
        const HMENU menu = CreatePopupMenu();
        if (first >= 0) {
            AppendMenu(menu, MF_STRING, id_play, L"Play");
            SetMenuDefaultItem(menu, id_play, FALSE);
        }
        AppendMenu(menu, MF_STRING, id_refresh, L"Refresh\tF5");
        const auto manager = contextmenu_manager::get();
        if (items.get_count() > 0) {
            AppendMenu(menu, MF_SEPARATOR, 0, nullptr);
            manager->init_context(items, 0);
            manager->win32_build_menu(menu, id_items, 0x7000);
        }
        const service_ptr_t<Panel> keep_alive(this); // the menu runs a message loop
        const int id = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_NONOTIFY | TPM_RETURNCMD, point.x, point.y, 0, m_wnd, nullptr);
        DestroyMenu(menu);
        if (id == id_play) play(first);
        else if (id == id_refresh) reload();
        else if (id >= id_items) manager->execute_by_id(id - id_items);
    }

    const ui_element_instance_callback_ptr m_callback;
    fb2k::CCoreDarkModeHooks m_dark;
    HWND m_wnd = nullptr;
    std::vector<mpd::Song> m_songs;
    std::string m_message = "Connecting...";
    std::wstring m_cell; // text handed to the list by the last LVN_GETDISPINFO
    bool m_loading = false, m_reload_again = false;
};

class PanelEntry : public ui_element {
public:
    GUID get_guid() override { return guid_panel; }
    GUID get_subclass() override { return ui_element_subclass_media_library_viewers; }
    void get_name(pfc::string_base& out) override { out = "MPD Favorites"; }
    bool get_description(pfc::string_base& out) override {
        out = "Shows the favorites playlist of an MPD server.";
        return true;
    }
    ui_element_instance_ptr instantiate(fb2k::hwnd_t parent, ui_element_config::ptr, ui_element_instance_callback_ptr callback) override {
        return fb2k::service_new<Panel>(parent, callback);
    }
    ui_element_config::ptr get_default_configuration() override { return ui_element_config::g_create_empty(guid_panel); }
    ui_element_children_enumerator_ptr enumerate_children(ui_element_config::ptr) override { return nullptr; }
};

service_factory_single_t<PanelEntry> g_panel_entry;

} // namespace

void refresh_panels() {
    for (Panel* panel : g_panels) panel->reload();
}
