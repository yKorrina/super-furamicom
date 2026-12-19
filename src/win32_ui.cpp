#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "win32_ui.hpp"
#include "windows_path.hpp"

#include <commctrl.h>
#include <algorithm>
#include <cmath>
#include <filesystem>

std::wstring utf8ToWide(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0);
    if (size <= 0) return {};
    std::wstring wide(size, L'\0');
    if (!MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), wide.data(), size)) return {};
    return wide;
}

namespace {

std::wstring menuLabel(const std::string& text) {
    std::wstring label;
    for (wchar_t ch : utf8ToWide(text)) {
        label += ch;
        if (ch == L'&') label += ch;
    }
    return label;
}

void setText(HWND control, const std::string& text) {
    SetWindowTextW(control, utf8ToWide(text).c_str());
}

constexpr wchar_t kLibraryClass[] = L"SuperFuramicomLibrary";

} // namespace

App::Win32Ui::Win32Ui(App& app) : app(app) {}

App::Win32Ui::~Win32Ui() {
    if (window) {
        RemoveWindowSubclass(window, windowProc, 0);
        setMenuVisible(false);
    }
    if (library) DestroyWindow(library);
    if (menu) DestroyMenu(menu);
    if (regular) DeleteObject(regular);
    if (bold) DeleteObject(bold);
}

bool App::Win32Ui::init(HWND hwnd) {
    window = hwnd;
    INITCOMMONCONTROLSEX controls{sizeof controls, ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES |
                                                  ICC_TAB_CLASSES | ICC_STANDARD_CLASSES};
    if (!InitCommonControlsEx(&controls)) return false;

    WNDCLASSW wc{};
    wc.lpfnWndProc = libraryProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    wc.lpszClassName = kLibraryClass;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    library = CreateWindowExW(WS_EX_CONTROLPARENT, kLibraryClass, L"", WS_CHILD | WS_CLIPCHILDREN,
                              0, 0, 0, 0, window, nullptr, wc.hInstance, this);
    if (!library) return false;

    empty_box = control(L"STATIC", L"", SS_WHITERECT | WS_BORDER);
    game_box = control(L"BUTTON", L"Game", BS_GROUPBOX);
    folders_box = control(L"BUTTON", L"ROM Folders", BS_GROUPBOX);
    const DWORD button = BS_PUSHBUTTON | WS_TABSTOP;
    play = control(L"BUTTON", L"Play", button, MPlay);
    open = control(L"BUTTON", L"Open ROM...", button, MOpenRom);
    add = control(L"BUTTON", L"Add Folder...", button, MAddFolder);
    settings = control(L"BUTTON", L"Settings...", button, MSettings);
    find_label = control(L"STATIC", L"Find:", SS_RIGHT | SS_CENTERIMAGE);
    find = control(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, Find);
    list = control(WC_LISTVIEWW, L"", WS_BORDER | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS |
                                     LVS_NOSORTHEADER | WS_TABSTOP, List);
    empty_title = control(L"STATIC", L"No games yet", SS_CENTER | SS_NOPREFIX);
    empty_hint = control(L"STATIC", L"Put your ROMs in this folder:", SS_CENTER);
    empty_path = control(L"STATIC", L"", SS_CENTER | SS_NOPREFIX | SS_PATHELLIPSIS);
    empty_first = control(L"BUTTON", L"", button, EmptyFirst);
    empty_second = control(L"BUTTON", L"", button, EmptySecond);
    game_title = control(L"STATIC", L"", SS_NOPREFIX | SS_ENDELLIPSIS);
    for (HWND& key : game_keys) key = control(L"STATIC", L"", SS_NOPREFIX);
    for (HWND& value : game_values) value = control(L"STATIC", L"", SS_NOPREFIX | SS_ENDELLIPSIS);
    folders_add = control(L"BUTTON", L"Add Folder...", button, MAddFolder);
    folders_refresh = control(L"BUTTON", L"Refresh", button, MRefresh);
    status = control(STATUSCLASSNAMEW, L"", CCS_NOPARENTALIGN | CCS_NORESIZE);
    if (!empty_box || !game_box || !folders_box || !play || !open || !add || !settings ||
        !find_label || !find || !list || !empty_title || !empty_hint || !empty_path ||
        !empty_first || !empty_second || !game_title || !folders_add ||
        !folders_refresh || !status) return false;
    for (HWND key : game_keys) if (!key) return false;
    for (HWND value : game_values) if (!value) return false;

    for (HWND child : {empty_box, game_box, folders_box})
        SetWindowPos(child, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    for (HWND child : {play, open, add, settings, find, list, empty_first, empty_second, folders_add, folders_refresh})
        if (!SetWindowSubclass(child, inputProc, 0, reinterpret_cast<DWORD_PTR>(this))) return false;
    SendMessageW(find, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"type to search"));
    SendMessageW(list, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    int column = 0;
    for (const wchar_t* name : {L"Title", L"Region", L"Save", L"File"}) {
        LVCOLUMNW item{};
        item.mask = LVCF_TEXT;
        item.pszText = const_cast<wchar_t*>(name);
        SendMessageW(list, LVM_INSERTCOLUMNW, column++, reinterpret_cast<LPARAM>(&item));
    }

    menu = CreateMenu();
    if (!menu) return false;
    for (const auto& entry : app.menus()) {
        HMENU popup = CreatePopupMenu();
        if (!popup) return false;
        if (!AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(popup), menuLabel(entry.title).c_str())) {
            DestroyMenu(popup);
            return false;
        }
        popups.push_back(popup);
        refreshMenu(popup);
    }
    updateFonts();
    return SetWindowSubclass(window, windowProc, 0, reinterpret_cast<DWORD_PTR>(this)) != FALSE;
}

HWND App::Win32Ui::control(const wchar_t* type, const wchar_t* title, DWORD style, int id) {
    HWND child = CreateWindowExW(0, type, title, WS_CHILD | WS_CLIPSIBLINGS | style,
                                 0, 0, 0, 0, library, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                 GetModuleHandleW(nullptr), nullptr);
    if (child && regular) SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(regular), TRUE);
    return child;
}

void App::Win32Ui::updateFonts() {
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof metrics;
    if (!SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof metrics, &metrics, 0)) return;
    HFONT next_regular = CreateFontIndirectW(&metrics.lfMessageFont);
    metrics.lfMessageFont.lfWeight = FW_BOLD;
    HFONT next_bold = CreateFontIndirectW(&metrics.lfMessageFont);
    if (!next_regular || !next_bold) {
        if (next_regular) DeleteObject(next_regular);
        if (next_bold) DeleteObject(next_bold);
        return;
    }
    for (HWND child = GetWindow(library, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(
            child == empty_title || child == game_title ? next_bold : next_regular), TRUE);
    if (regular) DeleteObject(regular);
    if (bold) DeleteObject(bold);
    regular = next_regular;
    bold = next_bold;
}

void App::Win32Ui::setMenuVisible(bool show) {
    if (show == attached) return;
    RECT client{};
    const bool preserve_size = !IsZoomed(window) && !IsIconic(window) &&
                               !(SDL_GetWindowFlags(app.window) & SDL_WINDOW_FULLSCREEN) &&
                               GetClientRect(window, &client);
    if (!SetMenu(window, show ? menu : nullptr)) return;
    attached = show;
    if (preserve_size) {
        RECT bounds = client;
        const auto style = static_cast<DWORD>(GetWindowLongPtrW(window, GWL_STYLE));
        const auto ex_style = static_cast<DWORD>(GetWindowLongPtrW(window, GWL_EXSTYLE));
        AdjustWindowRectEx(&bounds, style, show, ex_style);
        int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
        RECT outer{}, adjusted_client{};
        if (GetWindowRect(window, &outer) && GetClientRect(window, &adjusted_client)) {
            width = outer.right - outer.left + client.right - adjusted_client.right;
            height = outer.bottom - outer.top + client.bottom - adjusted_client.bottom;
        }
        SetWindowPos(window, nullptr, 0, 0, width, height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    DrawMenuBar(window);
}

void App::Win32Ui::refreshMenu(HMENU popup) {
    const auto position = std::find(popups.begin(), popups.end(), popup);
    if (position == popups.end()) return;
    const auto menus = app.menus();
    while (GetMenuItemCount(popup) > 0 && DeleteMenu(popup, 0, MF_BYPOSITION)) {}
    for (const auto& item : menus[position - popups.begin()].items) {
        if (!item.id) {
            AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
            continue;
        }
        std::wstring label = menuLabel(item.label);
        if (!item.shortcut.empty()) label += L'\t' + menuLabel(item.shortcut);
        UINT flags = MF_STRING | (item.checked ? MF_CHECKED : MF_UNCHECKED);
        if (!item.enabled || app.dialog != Dialog::None) flags |= MF_GRAYED;
        AppendMenuW(popup, flags, item.id, label.c_str());
    }
}

bool App::Win32Ui::sync() {
    setMenuVisible(!app.in_game || (app.settings.menu_in_game && !app.settings.fullscreen));
    const bool show = !app.in_game && app.dialog == Dialog::None;
    if (show) {
        if (rows_dirty) refreshRows();
        if (folders != app.settings.rom_folders) refreshFolders();
        if (!visible || layout_scale != app.scale) layout();
        refreshStatus();
    }
    if (show != visible) {
        visible = show;
        if (!show && IsChild(library, GetFocus())) SetFocus(window);
        ShowWindow(library, show ? SW_SHOWNA : SW_HIDE);
        if (show && GetFocus() == window) SetFocus(app.games.empty() ? find : list);
    }
    return visible;
}

void App::Win32Ui::dispatch() {
    while (app.running && !pending.empty()) {
        const int id = pending.front();
        pending.pop_front();
        if (app.dialog != Dialog::None) continue;
        if (id == Find) {
            const int len = GetWindowTextLengthW(find);
            std::wstring value(len + 1, L'\0');
            GetWindowTextW(find, value.data(), len + 1);
            app.filter = windows_path::wideToUtf8(value.c_str());
            app.updateShown();
            app.selected = 0;
            app.scroll = 0;
            refreshRows(false);
        } else if (id == EmptyFirst) {
            if (where.empty()) app.onMenu(MAddFolder);
            else app.openFolder(where);
        } else if (id == EmptySecond) {
            app.onMenu(where.empty() ? MOpenRom : MRefresh);
        } else {
            app.onMenu(id);
        }
    }
}

void App::Win32Ui::message(const std::string& title, const std::string& text) {
    MessageBoxW(window, utf8ToWide(text).c_str(), utf8ToWide(title).c_str(), MB_OK | MB_ICONINFORMATION);
}

void App::Win32Ui::refreshRows(bool update_filter) {
    rows_dirty = false;
    updating = true;
    if (update_filter) setText(find, app.filter);
    if (!app.games.empty() || ListView_GetItemCount(list)) {
        SendMessageW(list, WM_SETREDRAW, FALSE, 0);
        ListView_DeleteAllItems(list);
        for (int row = 0; row < (int)app.shown.size(); ++row) {
            const auto& g = app.games[app.shown[row]];
            const std::wstring title = utf8ToWide(g.title);
            LVITEMW item{};
            item.mask = LVIF_TEXT;
            item.iItem = row;
            item.pszText = const_cast<wchar_t*>(title.c_str());
            if (SendMessageW(list, LVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&item)) < 0) break;
            int col = 1;
            for (auto& value : {utf8ToWide(g.valid ? g.country : "?"), std::wstring(g.has_save ? L"Yes" : L""), utf8ToWide(g.file)}) {
                item.iSubItem = col++;
                item.pszText = const_cast<wchar_t*>(value.c_str());
                SendMessageW(list, LVM_SETITEMTEXTW, row, reinterpret_cast<LPARAM>(&item));
            }
        }
        if (app.selectedGame()) {
            ListView_SetItemState(list, app.selected, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_EnsureVisible(list, app.selected, FALSE);
        }
        SendMessageW(list, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(list, nullptr, TRUE);
    }
    where.clear();
    if (app.games.empty()) {
        for (const auto& folder : app.settings.rom_folders) {
            std::error_code ec;
            if (std::filesystem::is_directory(std::filesystem::u8path(folder), ec)) {
                where = folder;
                break;
            }
        }
    }
    setText(empty_path, where);
    SetWindowTextW(empty_first, where.empty() ? L"Add Folder..." : L"Open Folder");
    SetWindowTextW(empty_second, where.empty() ? L"Open ROM..." : L"Refresh");
    updating = false;
    refreshInfo();
    layout();
}

void App::Win32Ui::refreshInfo() {
    const GameEntry* game = app.selectedGame();
    EnableWindow(play, game != nullptr);
    if (!game) {
        setText(game_title, "Nothing selected.");
        for (HWND key : game_keys) setText(key, "");
        for (HWND value : game_values) setText(value, "");
        return;
    }
    std::string chip = game->valid ? game->chip : "";
    if (chip == "LoROM" || chip == "HiROM" || chip == "ExHiROM") chip.clear();
    const auto plus = chip.find(" + ");
    if (plus != std::string::npos) chip = chip.substr(plus + 3);
    setText(game_title, game->title);
    const std::string keys[] = {"Region:", "Save:", chip.empty() ? "File:" : "Chip:", chip.empty() ? "" : "File:"};
    const std::string values[] = {game->valid ? game->country + " (" + game->region + ")" : "unknown",
                                  !game->battery ? "no" : game->has_save ? "found" : "none yet",
                                  chip.empty() ? game->file : chip, chip.empty() ? "" : game->file};
    for (int i = 0; i < 4; ++i) {
        setText(game_keys[i], keys[i]);
        setText(game_values[i], values[i]);
    }
}

void App::Win32Ui::refreshFolders() {
    for (HWND label : folder_labels) DestroyWindow(label);
    folder_labels.clear();
    folders = app.settings.rom_folders;
    for (const auto& folder : folders)
        if (HWND label = control(L"STATIC", utf8ToWide(folder).c_str(), SS_NOPREFIX | SS_PATHELLIPSIS))
            folder_labels.push_back(label);
    layout();
}

void App::Win32Ui::refreshStatus() {
    const auto total = app.games.size();
    const std::string count = app.filter.empty()
        ? std::to_string(total) + (total == 1 ? " game" : " games")
        : std::to_string(app.shown.size()) + " of " + std::to_string(total);
    if (count != count_text) {
        SendMessageW(status, SB_SETTEXTW, 0, reinterpret_cast<LPARAM>(utf8ToWide(count).c_str()));
        count_text = count;
    }
    const std::string toast = SDL_GetTicks() < app.toast_until ? app.toast : "";
    if (toast != toast_text) {
        SendMessageW(status, SB_SETTEXTW, 1, reinterpret_cast<LPARAM>(utf8ToWide(toast).c_str()));
        toast_text = toast;
    }
}

void App::Win32Ui::layout() {
    RECT client{};
    GetClientRect(window, &client);
    if (client.right <= 0 || client.bottom <= 0) return;
    layout_scale = app.scale;
    const auto px = [&](int n) { return (int)std::lround(n * layout_scale); };
    const int W = (int)std::lround(client.right / layout_scale);
    const int H = (int)std::lround(client.bottom / layout_scale);
    MoveWindow(library, 0, 0, client.right, client.bottom, TRUE);
    const auto place = [&](HWND child, int x, int y, int w, int h, bool show = true) {
        SetWindowPos(child, nullptr, px(x), px(y), px(std::max(0, w)), px(std::max(0, h)),
                     SWP_NOZORDER | SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    };
    place(play, 8, 6, 60, 28);
    place(open, 74, 6, 108, 28);
    place(add, 188, 6, 112, 28);
    place(settings, 306, 6, 90, 28);
    const int find_w = std::clamp(W - 472, 140, 260);
    place(find_label, W - 50 - find_w, 8, 38, 24);
    place(find, W - 8 - find_w, 8, find_w, 24);

    const int status_h = 26, body_y = 44, panel_w = W >= 820 ? 270 : 0;
    const int list_w = W - 16 - (panel_w ? panel_w + 8 : 0);
    const int list_h = H - body_y - status_h - 8;
    const bool empty = app.games.empty();
    place(list, 8, body_y, list_w, list_h, !empty);
    const int column_widths[] = {std::max(170, list_w - 356), 80, 56, 200};
    for (int i = 0; i < 4; ++i)
        ListView_SetColumnWidth(list, i, px(column_widths[i]));
    place(empty_box, 8, body_y, list_w, list_h, empty);
    const int empty_y = body_y + list_h / 2 - 70;
    const bool has_folder = !where.empty();
    place(empty_title, 9, empty_y, list_w - 2, 24, empty);
    place(empty_hint, 9, empty_y + 30, list_w - 2, 20, empty && has_folder);
    place(empty_path, 18, empty_y + 52, list_w - 20, 20, empty && has_folder);
    const int button_x = 8 + (list_w - 264) / 2, button_y = empty_y + (has_folder ? 86 : 50);
    place(empty_first, button_x, button_y, 128, 28, empty);
    place(empty_second, button_x + 136, button_y, 128, 28, empty);

    const int panel_x = W - 8 - panel_w, panel_y = body_y - 6;
    place(game_box, panel_x, panel_y, panel_w, 176, panel_w && !empty);
    place(game_title, panel_x + 14, panel_y + 26, panel_w - 28, 20, panel_w && !empty);
    for (int i = 0; i < 4; ++i) {
        place(game_keys[i], panel_x + 14, panel_y + 52 + i * 20, 62, 20, panel_w && !empty);
        place(game_values[i], panel_x + 78, panel_y + 52 + i * 20, panel_w - 92, 20, panel_w && !empty);
    }
    const int folders_y = panel_y + (empty ? 0 : 184), folders_end = body_y + list_h;
    const bool show_folders = panel_w && folders_end - folders_y > 90;
    place(folders_box, panel_x, folders_y, panel_w, folders_end - folders_y, show_folders);
    int fy = folders_y + 26;
    for (HWND label : folder_labels) {
        place(label, panel_x + 14, fy, panel_w - 28, 20, show_folders && fy + 20 <= folders_end - 40);
        fy += 20;
    }
    place(folders_add, panel_x + 14, folders_end - 38, 118, 28, show_folders);
    place(folders_refresh, panel_x + 140, folders_end - 38, 100, 28, show_folders);
    place(status, 0, H - status_h, W, status_h);
    const int parts[] = {px(110), -1};
    SendMessageW(status, SB_SETPARTS, 2, reinterpret_cast<LPARAM>(parts));
}

LRESULT CALLBACK App::Win32Ui::windowProc(HWND hwnd, UINT event, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data) {
    auto& ui = *reinterpret_cast<Win32Ui*>(data);
    switch (event) {
    case WM_INITMENUPOPUP:
        if (!HIWORD(lp)) ui.refreshMenu(reinterpret_cast<HMENU>(wp));
        break;
    case WM_COMMAND:
        if (!lp && !HIWORD(wp) && ui.attached) {
            ui.pending.push_back(LOWORD(wp));
            return 0;
        }
        break;
    case WM_SIZE:
        if (ui.visible && wp != SIZE_MINIMIZED) ui.layout();
        break;
    case WM_DPICHANGED:
    case WM_SETTINGCHANGE:
        ui.updateFonts();
        break;
    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, windowProc, id);
        if (ui.attached) SetMenu(hwnd, nullptr);
        ui.window = ui.library = nullptr;
        break;
    }
    return DefSubclassProc(hwnd, event, wp, lp);
}

LRESULT CALLBACK App::Win32Ui::libraryProc(HWND hwnd, UINT event, WPARAM wp, LPARAM lp) {
    if (event == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* ui = reinterpret_cast<Win32Ui*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!ui) return DefWindowProcW(hwnd, event, wp, lp);
    switch (event) {
    case WM_COMMAND:
        if (LOWORD(wp) == Find && HIWORD(wp) == EN_CHANGE && !ui->updating) {
            if (ui->pending.empty() || ui->pending.back() != Find) ui->pending.push_back(Find);
        } else if (lp && HIWORD(wp) == BN_CLICKED) {
            ui->pending.push_back(LOWORD(wp));
        }
        return 0;
    case WM_NOTIFY: {
        const auto* note = reinterpret_cast<const NMHDR*>(lp);
        if (note->hwndFrom != ui->list || ui->updating) break;
        if (note->code == LVN_ITEMCHANGED) {
            const auto* item = reinterpret_cast<const NMLISTVIEW*>(lp);
            if ((item->uOldState ^ item->uNewState) & LVIS_SELECTED) {
                ui->app.selected = ListView_GetNextItem(ui->list, -1, LVNI_SELECTED);
                ui->refreshInfo();
            }
        } else if (note->code == NM_DBLCLK) {
            if (reinterpret_cast<const NMITEMACTIVATE*>(lp)->iItem >= 0) ui->pending.push_back(MPlay);
        } else if (note->code == NM_RETURN) {
            ui->pending.push_back(MPlay);
        }
        break;
    }
    case WM_CTLCOLORSTATIC: {
        const auto child = reinterpret_cast<HWND>(lp);
        if (child != ui->empty_title && child != ui->empty_hint && child != ui->empty_path) break;
        auto dc = reinterpret_cast<HDC>(wp);
        SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
        SetBkColor(dc, GetSysColor(COLOR_WINDOW));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
    }
    }
    return DefWindowProcW(hwnd, event, wp, lp);
}

LRESULT CALLBACK App::Win32Ui::inputProc(HWND hwnd, UINT event, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data) {
    auto& ui = *reinterpret_cast<Win32Ui*>(data);
    const bool search_control = hwnd == ui.find || hwnd == ui.list;
    if (event == WM_KEYDOWN || event == WM_SYSKEYDOWN) {
        const bool control = GetKeyState(VK_CONTROL) < 0;
        if (control && wp == 'O') {
            if (!(lp & (1L << 30))) ui.pending.push_back(MOpenRom);
            return 0;
        }
        if (hwnd == ui.find && !control && GetKeyState(VK_MENU) >= 0) {
            const UINT character = MapVirtualKeyW(static_cast<UINT>(wp), MAPVK_VK_TO_CHAR) & 0x7fffffff;
            if (wp == VK_BACK || (character >= L' ' && character != 0x7f))
                return DefSubclassProc(hwnd, event, wp, lp);
        }
    }
    if (event == WM_KEYDOWN || event == WM_KEYUP || event == WM_SYSKEYDOWN || event == WM_SYSKEYUP)
        SendMessageW(ui.window, event, wp, lp);
    if (event == WM_SYSKEYDOWN || event == WM_SYSKEYUP || (event == WM_SYSCHAR && wp == VK_RETURN))
        return 0;
    if (event == WM_KEYDOWN) {
        if (wp == VK_TAB) {
            SetFocus(GetNextDlgTabItem(ui.library, hwnd, GetKeyState(VK_SHIFT) < 0));
            return 0;
        }
        if (wp == VK_ESCAPE && search_control) {
            SetWindowTextW(ui.find, L"");
            return 0;
        }
    }
    if (event == WM_CHAR) {
        if (wp == VK_TAB || (wp == 15 && GetKeyState(VK_CONTROL) < 0) ||
            (wp == VK_ESCAPE && search_control)) return 0;
        if (hwnd == ui.list && (wp == VK_BACK || wp >= L' ') &&
            GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_MENU) >= 0) {
            const int end = GetWindowTextLengthW(ui.find);
            SetFocus(ui.find);
            SendMessageW(ui.find, EM_SETSEL, end, end);
            SendMessageW(ui.find, WM_CHAR, wp, lp);
            return 0;
        }
    }
    if (event == WM_NCDESTROY) RemoveWindowSubclass(hwnd, inputProc, id);
    return DefSubclassProc(hwnd, event, wp, lp);
}
