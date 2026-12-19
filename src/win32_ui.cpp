#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "win32_ui.hpp"
#include "windows_path.hpp"

#include <commctrl.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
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

std::string controlText(HWND control) {
    const int length = GetWindowTextLengthW(control);
    std::wstring text(length + 1, L'\0');
    GetWindowTextW(control, text.data(), length + 1);
    return windows_path::wideToUtf8(text.c_str());
}

constexpr wchar_t kLibraryClass[] = L"SuperFuramicomLibrary";
constexpr int kSetupWidth = 620, kSetupShort = 300, kSetupTall = 530;

void lowerControl(HWND control) {
    SetWindowPos(control, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void useUnfilledGroupBox(HWND box) {
    SetWindowTheme(box, L"", L"");
    SetWindowLongPtrW(box, GWL_EXSTYLE, GetWindowLongPtrW(box, GWL_EXSTYLE) | WS_EX_TRANSPARENT);
}

SDL_Scancode keyScancode(WPARAM key, LPARAM state) {
    if (key == VK_PAUSE) return SDL_SCANCODE_PAUSE;
    if (key == VK_NUMLOCK) return SDL_SCANCODE_NUMLOCKCLEAR;
    if (key == VK_SNAPSHOT) return SDL_SCANCODE_PRINTSCREEN;
    const bool extended = (state & (1L << 24)) != 0;
    const auto scan = static_cast<unsigned>((state >> 16) & 0xff);
    if (extended) {
        switch (scan) {
        case 0x1c: return SDL_SCANCODE_KP_ENTER;
        case 0x1d: return SDL_SCANCODE_RCTRL;
        case 0x35: return SDL_SCANCODE_KP_DIVIDE;
        case 0x38: return SDL_SCANCODE_RALT;
        case 0x47: return SDL_SCANCODE_HOME;
        case 0x48: return SDL_SCANCODE_UP;
        case 0x49: return SDL_SCANCODE_PAGEUP;
        case 0x4b: return SDL_SCANCODE_LEFT;
        case 0x4d: return SDL_SCANCODE_RIGHT;
        case 0x4f: return SDL_SCANCODE_END;
        case 0x50: return SDL_SCANCODE_DOWN;
        case 0x51: return SDL_SCANCODE_PAGEDOWN;
        case 0x52: return SDL_SCANCODE_INSERT;
        case 0x53: return SDL_SCANCODE_DELETE;
        case 0x5b: return SDL_SCANCODE_LGUI;
        case 0x5c: return SDL_SCANCODE_RGUI;
        case 0x5d: return SDL_SCANCODE_APPLICATION;
        default: return SDL_SCANCODE_UNKNOWN;
        }
    }
    static constexpr SDL_Scancode keys[] = {
        SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_ESCAPE, SDL_SCANCODE_1, SDL_SCANCODE_2, SDL_SCANCODE_3, SDL_SCANCODE_4,
        SDL_SCANCODE_5, SDL_SCANCODE_6, SDL_SCANCODE_7, SDL_SCANCODE_8, SDL_SCANCODE_9, SDL_SCANCODE_0,
        SDL_SCANCODE_MINUS, SDL_SCANCODE_EQUALS, SDL_SCANCODE_BACKSPACE, SDL_SCANCODE_TAB,
        SDL_SCANCODE_Q, SDL_SCANCODE_W, SDL_SCANCODE_E, SDL_SCANCODE_R, SDL_SCANCODE_T, SDL_SCANCODE_Y,
        SDL_SCANCODE_U, SDL_SCANCODE_I, SDL_SCANCODE_O, SDL_SCANCODE_P, SDL_SCANCODE_LEFTBRACKET,
        SDL_SCANCODE_RIGHTBRACKET, SDL_SCANCODE_RETURN, SDL_SCANCODE_LCTRL,
        SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_F, SDL_SCANCODE_G, SDL_SCANCODE_H,
        SDL_SCANCODE_J, SDL_SCANCODE_K, SDL_SCANCODE_L, SDL_SCANCODE_SEMICOLON, SDL_SCANCODE_APOSTROPHE,
        SDL_SCANCODE_GRAVE, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_BACKSLASH,
        SDL_SCANCODE_Z, SDL_SCANCODE_X, SDL_SCANCODE_C, SDL_SCANCODE_V, SDL_SCANCODE_B, SDL_SCANCODE_N,
        SDL_SCANCODE_M, SDL_SCANCODE_COMMA, SDL_SCANCODE_PERIOD, SDL_SCANCODE_SLASH, SDL_SCANCODE_RSHIFT,
        SDL_SCANCODE_KP_MULTIPLY, SDL_SCANCODE_LALT, SDL_SCANCODE_SPACE, SDL_SCANCODE_CAPSLOCK,
        SDL_SCANCODE_F1, SDL_SCANCODE_F2, SDL_SCANCODE_F3, SDL_SCANCODE_F4, SDL_SCANCODE_F5,
        SDL_SCANCODE_F6, SDL_SCANCODE_F7, SDL_SCANCODE_F8, SDL_SCANCODE_F9, SDL_SCANCODE_F10,
        SDL_SCANCODE_NUMLOCKCLEAR, SDL_SCANCODE_SCROLLLOCK, SDL_SCANCODE_KP_7, SDL_SCANCODE_KP_8,
        SDL_SCANCODE_KP_9, SDL_SCANCODE_KP_MINUS, SDL_SCANCODE_KP_4, SDL_SCANCODE_KP_5,
        SDL_SCANCODE_KP_6, SDL_SCANCODE_KP_PLUS, SDL_SCANCODE_KP_1, SDL_SCANCODE_KP_2,
        SDL_SCANCODE_KP_3, SDL_SCANCODE_KP_0, SDL_SCANCODE_KP_PERIOD, SDL_SCANCODE_UNKNOWN,
        SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_NONUSBACKSLASH, SDL_SCANCODE_F11, SDL_SCANCODE_F12,
    };
    if (key >= VK_F13 && key <= VK_F24) return static_cast<SDL_Scancode>(SDL_SCANCODE_F13 + key - VK_F13);
    return scan < sizeof keys / sizeof *keys ? keys[scan] : SDL_SCANCODE_UNKNOWN;
}

} // namespace

App::Win32Ui::Win32Ui(App& app) : app(app) {}

thread_local App::Win32Ui* App::Win32Ui::message_hook_owner = nullptr;

App::Win32Ui::~Win32Ui() {
    closeDialogWindow();
    if (message_hook) {
        UnhookWindowsHookEx(message_hook);
        message_hook_owner = nullptr;
    }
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
    useUnfilledGroupBox(game_box);
    useUnfilledGroupBox(folders_box);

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
    if (!SetWindowSubclass(window, windowProc, 0, reinterpret_cast<DWORD_PTR>(this))) return false;
    message_hook = SetWindowsHookExW(WH_GETMESSAGE, dialogMessages, nullptr, GetCurrentThreadId());
    if (!message_hook) return false;
    message_hook_owner = this;
    return true;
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
    if (dialog_window)
        for (HWND child = GetWindow(dialog_window, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(next_regular), TRUE);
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
    syncDialog();
    return visible;
}

void App::Win32Ui::dispatch() {
    while (app.running && open_dialog == app.dialog && !pending_dialog.empty()) {
        const int id = pending_dialog.front();
        pending_dialog.pop_front();
        const auto it = dialog_actions.find(id);
        if (it != dialog_actions.end()) {
            auto action = it->second;
            action();
        }
    }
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

bool App::Win32Ui::hasModelessDialog() const {
    switch (app.dialog) {
    case Dialog::Pause:
    case Dialog::Netplay:
    case Dialog::Settings:
    case Dialog::Setup:
    case Dialog::About:
    case Dialog::Message: return true;
    default: return false;
    }
}

LRESULT CALLBACK App::Win32Ui::dialogMessages(int code, WPARAM wp, LPARAM lp) {
    const auto result = CallNextHookEx(nullptr, code, wp, lp);
    if (code != HC_ACTION || wp != PM_REMOVE || !message_hook_owner) return result;
    auto& ui = *message_hook_owner;
    auto& msg = *reinterpret_cast<MSG*>(lp);
    const HWND dialog = ui.dialog_window;
    if (!dialog || (msg.hwnd != dialog && !IsChild(dialog, msg.hwnd)) ||
        msg.message < WM_KEYFIRST || msg.message > WM_KEYLAST) return result;
    if (ui.active_binding >= 0 && (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN)) {
        if (!(msg.lParam & (1L << 30))) {
            const auto sc = keyScancode(msg.wParam, msg.lParam);
            if (msg.wParam == VK_ESCAPE || sc != SDL_SCANCODE_UNKNOWN) {
                if (msg.wParam != VK_ESCAPE) {
                    if (ui.active_binding >= 100) ui.app.edit.hotkeys[ui.active_binding - 100] = sc;
                    else ui.app.edit.keys[ui.active_binding] = sc;
                }
                ui.active_binding = -1;
                ui.refreshDialog();
            }
        }
        msg.message = WM_NULL;
    } else if (IsDialogMessageW(dialog, &msg)) {
        msg.message = WM_NULL;
    }
    return result;
}

LRESULT CALLBACK App::Win32Ui::dialogProc(HWND hwnd, UINT event, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR data) {
    auto& ui = *reinterpret_cast<Win32Ui*>(data);
    switch (event) {
    case WM_CLOSE:
        ui.pending_dialog.push_back(IDCANCEL);
        return 0;
    case WM_DROPFILES: {
        const auto drop = reinterpret_cast<HDROP>(wp);
        if (ui.app.dialog == Dialog::Setup && ui.app.setup_page == 1) {
            const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
            for (UINT i = 0; i < count; ++i) {
                std::wstring path(DragQueryFileW(drop, i, nullptr, 0) + 1, L'\0');
                if (!DragQueryFileW(drop, i, path.data(), static_cast<UINT>(path.size()))) continue;
                std::error_code ec;
                if (!std::filesystem::is_directory(path.c_str(), ec)) continue;
                ui.app.setup_have = windows_path::wideToUtf8(path.c_str());
                ui.app.setup_choice = 0;
                ui.setup_scan_after = 0;
                break;
            }
        }
        DragFinish(drop);
        return 0;
    }
    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, dialogProc, 0);
        break;
    case WM_COMMAND:
        if (HIWORD(wp) == EN_SETFOCUS && lp && (GetKeyState(VK_LBUTTON) & 0x8000) != 0 &&
            ui.app.dialog == Dialog::Setup && ui.app.setup_page == 1) {
            const HWND control = reinterpret_cast<HWND>(lp);
            if (control == ui.setup_have || control == ui.setup_new) {
                ui.app.setup_choice = control == ui.setup_have ? 0 : 1;
                ui.refreshSetupFolders();
                return 0;
            }
        }
        if (const auto it = ui.dialog_changes.find(reinterpret_cast<HWND>(lp)); it != ui.dialog_changes.end()) {
            if (HIWORD(wp) == CBN_SELCHANGE || HIWORD(wp) == EN_CHANGE) {
                auto change = it->second;
                change();
            }
        } else if (HIWORD(wp) == BN_CLICKED) {
            ui.pending_dialog.push_back(LOWORD(wp));
        }
        return 0;
    case WM_HSCROLL:
        if (const auto it = ui.sliders.find(reinterpret_cast<HWND>(lp)); it != ui.sliders.end()) it->second();
        return 0;
    case WM_NOTIFY: {
        const auto& notice = *reinterpret_cast<NMHDR*>(lp);
        if (notice.hwndFrom == ui.tabs && notice.code == TCN_SELCHANGE)
            ui.pending_dialog.push_back(3);
        return 0;
    }
    }
    return DefSubclassProc(hwnd, event, wp, lp);
}

void App::Win32Ui::closeDialogWindow() {
    if (dialog_window) DestroyWindow(dialog_window);
    dialog_window = tabs = net_port = net_address = net_status = folder_list = nullptr;
    setup_have = setup_new = setup_have_radio = setup_new_radio = setup_status = setup_next = nullptr;
    dialog_actions.clear();
    dialog_changes.clear();
    sliders.clear();
    pending_dialog.clear();
    page_controls.clear();
    binding_buttons.clear();
    active_binding = -1;
    open_dialog = Dialog::None;
}

void App::Win32Ui::syncDialog() {
    if (open_dialog == app.dialog && (open_dialog != Dialog::Message ||
        (dialog_title == app.message_title && dialog_text == app.message_text))) {
        if (dialog_window) refreshDialog();
        return;
    }
    closeDialogWindow();
    if (!hasModelessDialog()) return;

    int width = 480, height = 340;
    const auto kind = app.dialog;
    switch (kind) {
    case Dialog::Pause: dialog_title = "Paused"; width = 280; height = 334; break;
    case Dialog::Netplay: dialog_title = "Netplay"; width = 520; height = 300; break;
    case Dialog::Settings: dialog_title = "Settings"; width = 620; height = 530; break;
    case Dialog::Setup: dialog_title = "Super Furamicom Setup"; width = kSetupWidth; height = kSetupTall; break;
    case Dialog::About: dialog_title = "About Super Furamicom"; break;
    case Dialog::Message:
        dialog_title = app.message_title; dialog_text = app.message_text;
        height = 170;
        break;
    default: return;
    }
    RECT screen{}, owner{};
    GetWindowRect(window, &owner);
    MONITORINFO monitor{};
    monitor.cbSize = sizeof monitor;
    if (GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor))
        screen = monitor.rcWork;
    else SystemParametersInfoW(SPI_GETWORKAREA, 0, &screen, 0);
    dialog_scale = std::min({std::max(1.0f, app.scale),
                             (screen.right - screen.left - 24.0f) / width,
                             (screen.bottom - screen.top - 44.0f) / height});
    constexpr DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN | DS_MODALFRAME;
    constexpr DWORD ex = WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT;
    RECT size{0, 0, dialogPx(width), dialogPx(height)};
    AdjustWindowRectEx(&size, style, FALSE, ex);
    const int w = size.right - size.left, h = size.bottom - size.top;
    const int x = std::clamp<int>((owner.left + owner.right - w) / 2, screen.left,
                                  std::max(screen.left, screen.right - w));
    const int y = std::clamp<int>((owner.top + owner.bottom - h) / 2, screen.top,
                                  std::max(screen.top, screen.bottom - h));
    dialog_window = CreateWindowExW(ex, L"#32770", utf8ToWide(dialog_title).c_str(), style,
                                    x, y, w, h, window, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!dialog_window || !SetWindowSubclass(dialog_window, dialogProc, 0, reinterpret_cast<DWORD_PTR>(this))) {
        closeDialogWindow();
        app.dialog = Dialog::None;
        return;
    }
    app.trackWindowMotion(dialog_window);
    open_dialog = kind;
    next_dialog_id = 100;
    const auto close = [this] { app.dialog = Dialog::None; };
    dialog_actions[IDCANCEL] = close;
    if (kind == Dialog::Pause) buildPause();
    else if (kind == Dialog::Settings) buildSettings();
    else if (kind == Dialog::Setup) buildSetup();
    else if (kind == Dialog::Netplay) buildNetplay();
    else {
        const bool about = kind == Dialog::About;
        const std::string content = about ? App::aboutText() : dialog_text;
        dialogControl(L"STATIC", content, SS_NOPREFIX | (about ? SS_CENTER : SS_LEFT),
                      {18, 18, width - 36, height - 70});
        dialogButton("OK", {(width - 88) / 2, height - 42, 88, 28}, close, true, IDOK);
    }
    SendMessageW(dialog_window, DM_SETDEFID, IDOK, 0);
    refreshDialog();
    ShowWindow(dialog_window, SW_SHOW);
    SetFocus(GetNextDlgTabItem(dialog_window, nullptr, FALSE));
}

int App::Win32Ui::dialogPx(int n) const {
    return (int)std::lround(n * dialog_scale);
}

HWND App::Win32Ui::dialogControl(const wchar_t* type, const std::string& title, DWORD style,
                                ui::Rect r, int id, DWORD ex_style) {
    HWND child = CreateWindowExW(ex_style, type, utf8ToWide(title).c_str(),
                                 WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | style,
                                 dialogPx(r.x), dialogPx(r.y), dialogPx(r.w), dialogPx(r.h),
                                 dialog_window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                 GetModuleHandleW(nullptr), nullptr);
    if (regular) SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(regular), FALSE);
    if (building_page) page_controls.push_back(child);
    return child;
}

HWND App::Win32Ui::dialogButton(const std::string& text, ui::Rect r, std::function<void()> action,
                               bool enabled, int id) {
    if (!id) id = next_dialog_id++;
    dialog_actions[id] = std::move(action);
    return dialogControl(L"BUTTON", text, WS_TABSTOP | (id == IDOK ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON) |
                         (enabled ? 0 : WS_DISABLED), r, id);
}

void App::Win32Ui::buildPause() {
    int y = 12;
    auto button = [&](const char* name, int menu = 0, int id = 0) {
        const auto hwnd = dialogButton(name, {20, y, 240, 30}, [this, menu] {
            if ((menu == MLoadState || menu == MReset || menu == MPower) && app.net.active()) return;
            app.dialog = Dialog::None;
            if (menu) app.onMenu(menu);
        }, true, id);
        y += 35;
        return hwnd;
    };
    button("Resume", 0, IDOK);
    button("Save State", MSaveState);
    pause_load = button("Load State", MLoadState);
    pause_reset = button("Reset", MReset);
    pause_power = button("Power Cycle", MPower);
    button("Save Screenshot", MScreenshot);
    button("Settings...", MSettings);
    button("Back to Game List", MCloseGame);
    button("Quit", MExit);
}

void App::Win32Ui::buildNetplay() {
    dialogControl(L"STATIC", "Both players need the same game. Player 1 hosts, player 2 joins.",
                  SS_NOPREFIX, {18, 12, 484, 24});
    dialogControl(L"STATIC", "Port:", SS_CENTERIMAGE, {26, 68, 50, 26});
    dialogControl(L"STATIC", "Address:", SS_CENTERIMAGE, {26, 154, 64, 26});
    net_port = dialogControl(L"EDIT", app.net_port, WS_TABSTOP | ES_AUTOHSCROLL | ES_NUMBER,
                             {76, 68, 90, 26}, next_dialog_id++, WS_EX_CLIENTEDGE);
    net_address = dialogControl(L"EDIT", app.net_address, WS_TABSTOP | ES_AUTOHSCROLL,
                                {96, 154, 200, 26}, next_dialog_id++, WS_EX_CLIENTEDGE);
    dialog_changes[net_port] = [this] { app.net_port = controlText(net_port); };
    dialog_changes[net_address] = [this] { app.net_address = controlText(net_address); };
    net_host = dialogButton("Host Game", {358, 67, 136, 28}, [this] {
        if (app.in_game && !app.net.active()) app.hostNetplay();
    });
    net_join = dialogButton("Join Game", {358, 153, 136, 28}, [this] {
        if (app.in_game && !app.net.active()) app.joinNetplay();
    });
    net_status = dialogControl(L"STATIC", "", SS_NOPREFIX, {16, 210, 484, 30});
    net_status_text.clear();
    net_disconnect = dialogButton("Disconnect", {12, 258, 120, 28}, [this] { app.net.stop(); });
    dialogButton("Close", {420, 258, 88, 28}, [this] { app.dialog = Dialog::None; }, true, IDOK);
    useUnfilledGroupBox(dialogControl(L"BUTTON", "Host (player 1)", BS_GROUPBOX, {12, 38, 496, 76}));
    useUnfilledGroupBox(dialogControl(L"BUTTON", "Join (player 2)", BS_GROUPBOX, {12, 124, 496, 76}));
}

void App::Win32Ui::buildSettings() {
    tabs = dialogControl(WC_TABCONTROLW, "", WS_TABSTOP, {12, 12, 596, 468});
    dialog_actions[3] = [this] {
        const int page = TabCtrl_GetCurSel(tabs);
        if (page < 0 || page == app.settings_tab) return;
        app.settings_tab = page;
        buildOptionsPage();
    };
    const int advanced_id = next_dialog_id++;
    HWND advanced = dialogControl(L"BUTTON", "Show advanced settings", BS_AUTOCHECKBOX | WS_TABSTOP,
                                  {16, 491, 220, 28}, advanced_id);
    SendMessageW(advanced, BM_SETCHECK, app.edit.show_advanced ? BST_CHECKED : BST_UNCHECKED, 0);
    dialog_actions[advanced_id] = [this, advanced] {
        app.edit.show_advanced = SendMessageW(advanced, BM_GETCHECK, 0, 0) == BST_CHECKED;
        updateSettingsTabs();
    };
    dialogButton("OK", {328, 491, 88, 28}, [this] {
        app.commitSettings();
        app.dialog = Dialog::None;
    }, true, IDOK);
    dialogButton("Cancel", {424, 491, 88, 28}, [this] { app.dialog = Dialog::None; }, true, IDCANCEL);
    dialogButton("Apply", {520, 491, 88, 28}, [this] { app.commitSettings(); });
    updateSettingsTabs();
}

void App::Win32Ui::updateSettingsTabs() {
    static constexpr const wchar_t* captions[] = {L"Video", L"Sound", L"Controls", L"Games", L"Emulation"};
    const int count = app.edit.show_advanced ? 5 : 4;
    if (app.settings_tab >= count) app.settings_tab = 0;
    TabCtrl_DeleteAllItems(tabs);
    for (int i = 0; i < count; ++i) {
        TCITEMW item{};
        item.mask = TCIF_TEXT;
        item.pszText = const_cast<wchar_t*>(captions[i]);
        SendMessageW(tabs, TCM_INSERTITEMW, i, reinterpret_cast<LPARAM>(&item));
    }
    TabCtrl_SetCurSel(tabs, app.settings_tab);
    buildOptionsPage();
}

void App::Win32Ui::clearOptionsPage() {
    if (std::find(page_controls.begin(), page_controls.end(), GetFocus()) != page_controls.end())
        SetFocus(tabs ? tabs : GetDlgItem(dialog_window, IDOK));
    for (HWND child : page_controls) {
        dialog_actions.erase(GetDlgCtrlID(child));
        sliders.erase(child);
        dialog_changes.erase(child);
        DestroyWindow(child);
    }
    page_controls.clear();
    binding_buttons.clear();
    active_binding = -1;
    folder_list = nullptr;
}

void App::Win32Ui::buildOptionsPage() {
    const HWND focus = GetFocus();
    const int focus_id = std::find(page_controls.begin(), page_controls.end(), focus) != page_controls.end()
                         ? GetDlgCtrlID(focus) : 0;
    clearOptionsPage();
    building_page = true;
    auto& edit = app.edit;
    const bool setup = open_dialog == Dialog::Setup;
    int x = 28, y = setup ? 72 : 52, w = 564, group_y = 0;
    const auto label = [&](const std::string& caption, ui::Rect r, DWORD style = SS_CENTERIMAGE) {
        return dialogControl(L"STATIC", caption, style | SS_NOPREFIX, r);
    };
    const auto check = [&](const char* caption, bool& value) {
        const int id = next_dialog_id++;
        HWND box = dialogControl(L"BUTTON", caption, BS_AUTOCHECKBOX | WS_TABSTOP, {x, y, w, 22}, id);
        SendMessageW(box, BM_SETCHECK, value ? BST_CHECKED : BST_UNCHECKED, 0);
        dialog_actions[id] = [box, &value] { value = SendMessageW(box, BM_GETCHECK, 0, 0) == BST_CHECKED; };
        y += 27;
    };
    const auto select = [&](const char* caption, int index, const std::vector<std::string>& names,
                            std::function<void(int)> change, int id = 0) {
        const int label_w = std::min(160, w * 2 / 5);
        label(caption, {x, y, label_w - 3, 24});
        HWND box = dialogControl(L"COMBOBOX", "", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL,
                                 {x + label_w, y, std::min(260, w - label_w), 220}, id ? id : next_dialog_id++);
        for (const auto& name : names)
            SendMessageW(box, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(utf8ToWide(name).c_str()));
        SendMessageW(box, CB_SETCURSEL, std::clamp(index, 0, static_cast<int>(names.size()) - 1), 0);
        id = GetDlgCtrlID(box);
        dialog_changes[box] = [this, id] { pending_dialog.push_back(id); };
        dialog_actions[id] = [box, change = std::move(change)] {
            const int item = static_cast<int>(SendMessageW(box, CB_GETCURSEL, 0, 0));
            if (item >= 0) change(item);
        };
        y += 32;
        return box;
    };
    const auto combo = [&](const char* caption, int& value, const std::vector<std::string>& names) {
        select(caption, value, names, [&value](int i) { value = i; });
    };
    const auto pick = [&](const char* caption, int& value, const std::vector<int>& values,
                          const std::vector<std::string>& names) {
        const auto it = std::find(values.begin(), values.end(), value);
        select(caption, it == values.end() ? 0 : static_cast<int>(it - values.begin()), names,
               [&value, values](int i) { value = values[i]; });
    };
    HWND preset = nullptr;
    const auto slider = [&](const char* caption, int& value, int lo, int hi,
                            const char* unit = "%", bool crt = false) {
        const int label_w = std::min(160, w * 2 / 5);
        const int track_w = std::min(260, w - label_w - 44);
        label(caption, {x, y, label_w - 4, 26});
        HWND track = dialogControl(TRACKBAR_CLASSW, "", WS_TABSTOP | TBS_NOTICKS,
                                   {x + label_w, y, track_w, 26}, next_dialog_id++);
        HWND readout = label("", {x + label_w + track_w + 3, y, 48, 26});
        const auto show = [readout, unit](int position) {
            char formatted[24];
            if (unit) std::snprintf(formatted, sizeof formatted, "%d%s", position, unit);
            else std::snprintf(formatted, sizeof formatted, "%d.%02d", position / 100, position % 100);
            setText(readout, formatted);
        };
        SendMessageW(track, TBM_SETRANGEMIN, FALSE, lo);
        SendMessageW(track, TBM_SETRANGEMAX, FALSE, hi);
        SendMessageW(track, TBM_SETPOS, TRUE, value);
        show(value);
        sliders[track] = [this, track, show, &value, crt, preset] {
            const int position = static_cast<int>(SendMessageW(track, TBM_GETPOS, 0, 0));
            if (position == value) return;
            value = position;
            show(value);
            if (crt) {
                app.edit.crt_preset = 0;
                SendMessageW(preset, CB_SETCURSEL, 0, 0);
            }
        };
        y += 32;
    };
    const auto columns = [&](const auto& left, const auto& right) {
        const int base_x = x, base_y = y, base_w = w;
        w = (w - 12) / 2;
        left();
        const int left_end = y;
        x += w + 12;
        y = base_y;
        right();
        y = std::max(y, left_end);
        x = base_x;
        w = base_w;
    };
    const auto beginAdvanced = [&] {
        group_y = y + 6;
        y = group_y + 23;
        x += 12;
        w -= 24;
    };
    const auto endAdvanced = [&] {
        x -= 12;
        w += 24;
        dialogControl(L"BUTTON", "Advanced", BS_GROUPBOX, {x, group_y, w, y - group_y + 4});
    };

    switch (setup ? app.setup_page - 2 : app.settings_tab) {
    case 0: {
        edit.refreshCrtPreset();
        columns([&] {
            combo("Shape:", edit.aspect, {"TV (8:7)", "4:3", "Square pixels"});
            combo("Scaling:", edit.filter, {"Sharp", "Pixelated", "Smooth"});
            combo("Video signal:", edit.video_out, {"RGB", "Component", "S-Video", "Composite"});
        }, [&] {
            std::vector<std::string> names;
            for (int i = 0; i < ui::themeCount(); ++i) names.push_back(ui::themeAt(i).name);
            select("Theme:", ui::findTheme(edit.theme), names,
                   [&edit](int i) { edit.theme = ui::themeAt(i).name; });
            pick("Interface size:", edit.ui_scale, {0, 100, 125, 150, 175, 200, 250},
                 {"Automatic", "100%", "125%", "150%", "175%", "200%", "250%"});
            preset = select("CRT preset:", edit.crt_preset, {"Custom", "Consumer TV", "PVM", "Arcade", "Living Room"},
                            [this, &edit](int i) {
                                if (i == 0) edit.crt_preset = 0;
                                else edit.applyCrtPreset(i);
                                buildOptionsPage();
                            }, CrtPreset);
        });
        const int row = y, column = w / 4;
        w = column;
        check("CRT filter", edit.crt);
        x += column; y = row;
        check("Fullscreen", edit.fullscreen);
        x += column; y = row;
        check("Show frame rate", edit.show_fps);
        x += column; y = row;
        check("Show frametime graph", edit.show_frametime);
        x = 28; w = 564;
        if (!edit.show_advanced) break;
        beginAdvanced();
        select("Options:", app.video_advanced_group, {"Phosphors", "Geometry", "Color", "Signal", "Timing and scaling"},
               [this](int i) { app.video_advanced_group = i; buildOptionsPage(); }, VideoOptions);
        switch (app.video_advanced_group) {
        case 0:
            columns([&] {
                select("Phosphor mask:", edit.crt_mask, {"None", "Aperture Grille", "Slot Mask", "Shadow Mask"},
                       [this, preset](int i) {
                           app.edit.crt_mask = i;
                           app.edit.crt_preset = 0;
                           SendMessageW(preset, CB_SETCURSEL, 0, 0);
                       });
                slider("Scanlines:", edit.crt_scanlines, 0, 100, "%", true);
            }, [&] {
                slider("Mask strength:", edit.crt_mask_strength, 0, 100, "%", true);
                slider("Bloom:", edit.crt_bloom, 0, 100, "%", true);
            });
            break;
        case 1:
            columns([&] {
                slider("Curvature:", edit.crt_curvature, 0, 100, "%", true);
                slider("Vignette:", edit.crt_vignette, 0, 100, "%", true);
            }, [&] { slider("Convergence:", edit.crt_convergence, 0, 100, "%", true); });
            break;
        case 2:
            columns([&] {
                slider("Gamma:", edit.crt_gamma, 180, 280, nullptr, true);
                slider("Brightness:", edit.crt_brightness, -50, 50, "%", true);
            }, [&] {
                slider("Contrast:", edit.crt_contrast, 50, 150, "%", true);
                slider("Saturation:", edit.crt_saturation, 0, 200, "%", true);
            });
            break;
        case 3:
            columns([&] {
                slider("Sharpness:", edit.video_sharpness, 0, 100);
                slider("Hue:", edit.video_hue, -45, 45, " deg");
                slider("Noise:", edit.crt_noise, 0, 100, "%", true);
            }, [&] {
                check("Comb filter (Composite)", edit.video_comb);
                check("RGB cable rolloff", edit.video_rgb_bw);
            });
            break;
        default:
            columns([&] {
                combo("Run-ahead:", edit.run_ahead, {"Off", "1 frame", "2 frames", "3 frames", "4 frames"});
                check("Frame delay", edit.frame_delay);
                check("Vertical sync", edit.vsync);
            }, [&] {
                check("Integer scaling", edit.integer_scale);
                check("Menu bar while playing", edit.menu_in_game);
            });
            break;
        }
        endAdvanced();
        break;
    }
    case 1:
        check("Sound", edit.audio);
        slider("Volume:", edit.volume, 0, 100);
        if (edit.show_advanced) {
            beginAdvanced();
            pick("Buffer:", edit.audio_ms, {16, 20, 24, 32, 48, 64, 96},
                 {"16 ms", "20 ms", "24 ms", "32 ms", "48 ms", "64 ms", "96 ms"});
            check("Interpolation", edit.interpolation);
            check("Echo", edit.echo);
            endAdvanced();
        }
        break;
    case 2: {
        columns([&] { combo("Port 1:", edit.port1, {"Automatic", "Controller", "Mouse"}); },
                [&] { combo("Port 2:", edit.port2, {"Automatic", "Controller", "Mouse", "Super Scope", "Multitap"}); });
        const int col_w = (w - 12) / 2;
        const auto keyGrid = [&](const auto& table, int base, int label_w) {
            for (int i = 0; i < static_cast<int>(table.size()); ++i) {
                const int cx = x + (i % 2) * (col_w + 12), cy = y + (i / 2) * 27;
                label(table[i].name, {cx, cy, label_w, 24});
                HWND button = dialogButton("", {cx + label_w + 2, cy, col_w - label_w - 6, 24}, [this, index = base + i] {
                    active_binding = index;
                    refreshDialog();
                });
                binding_buttons.emplace_back(base + i, button);
            }
            y += static_cast<int>((table.size() + 1) / 2) * 27;
        };
        keyGrid(buttonTable(), 0, 70);
        y += 6;
        dialogControl(L"STATIC", "", SS_ETCHEDHORZ, {x, y, w, 2});
        y += 7;
        keyGrid(hotkeyTable(), 100, 140);
        y += 6;
        dialogButton("Default Keys", {x + w - 130, y, 130, 26}, [this, &edit] {
            const Settings fresh;
            edit.keys = fresh.keys;
            edit.hotkeys = fresh.hotkeys;
            active_binding = -1;
            refreshDialog();
        });
        w -= 140;
        check("Use game controllers", edit.gamepads);
        refreshDialog();
        break;
    }
    case 3: {
        label("ROM folders:", {x, y, w, 20});
        y += 24;
        const int list_h = edit.show_advanced ? 120 : 170;
        folder_list = dialogControl(WC_LISTVIEWW, "", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS |
                                    LVS_NOSORTHEADER | WS_TABSTOP, {x, y, w - 110, list_h}, next_dialog_id++, WS_EX_CLIENTEDGE);
        SendMessageW(folder_list, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH;
        column.pszText = const_cast<wchar_t*>(L"Folder");
        column.cx = dialogPx(w - 130);
        SendMessageW(folder_list, LVM_INSERTCOLUMNW, 0, reinterpret_cast<LPARAM>(&column));
        for (int i = 0; i < static_cast<int>(edit.rom_folders.size()); ++i) {
            auto name = utf8ToWide(edit.rom_folders[i]);
            LVITEMW item{};
            item.mask = LVIF_TEXT;
            item.iItem = i;
            item.pszText = name.data();
            SendMessageW(folder_list, LVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&item));
        }
        if (!edit.rom_folders.empty()) {
            folder_sel = std::clamp(folder_sel, 0, static_cast<int>(edit.rom_folders.size()) - 1);
            ListView_SetItemState(folder_list, folder_sel, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        }
        dialogButton("Add...", {x + w - 100, y, 100, 28}, [this, &edit] {
            std::string path;
            if (!app.nativePickFolder(path)) return;
            edit.rom_folders.push_back(path);
            folder_sel = static_cast<int>(edit.rom_folders.size()) - 1;
            buildOptionsPage();
        });
        dialogButton("Remove", {x + w - 100, y + 34, 100, 28}, [this, &edit] {
            const int index = ListView_GetNextItem(folder_list, -1, LVNI_SELECTED);
            if (index < 0 || index >= static_cast<int>(edit.rom_folders.size())) return;
            edit.rom_folders.erase(edit.rom_folders.begin() + index);
            folder_sel = index;
            buildOptionsPage();
        }, !edit.rom_folders.empty());
        dialogButton("Open", {x + w - 100, y + 68, 100, 28}, [this, &edit] {
            const int index = ListView_GetNextItem(folder_list, -1, LVNI_SELECTED);
            if (index >= 0 && index < static_cast<int>(edit.rom_folders.size())) app.openFolder(edit.rom_folders[index]);
        }, !edit.rom_folders.empty());
        y += list_h + 12;
        pick("Fast forward:", edit.fast_forward, {2, 3, 4, 5, 6, 8}, {"2x", "3x", "4x", "5x", "6x", "8x"});
        check("Rewind", edit.rewind);
        check("Pause in the background", edit.pause_unfocused);
        if (edit.show_advanced) {
            beginAdvanced();
            pick("Rewind length:", edit.rewind_seconds, {10, 30, 60, 120},
                 {"10 seconds", "30 seconds", "1 minute", "2 minutes"});
            pick("Write saves every:", edit.save_interval, {5, 10, 30, 60},
                 {"5 seconds", "10 seconds", "30 seconds", "60 seconds"});
            endAdvanced();
        }
        break;
    }
    case 4:
        combo("Region:", edit.region, {"Automatic", "NTSC (60 Hz)", "PAL (50 Hz)"});
        pick("SuperFX speed:", edit.superfx_speed, {100, 150, 200, 300, 400}, {"100%", "150%", "200%", "300%", "400%"});
        combo("RAM at power on:", edit.power_on_ram, {"Console pattern", "Zeros", "Random"});
        check("Sprite limit", edit.sprite_limit);
        check("Allow left+right and up+down", edit.allow_opposite);
        check("Open the Visualizer with each game", edit.visualizer);
        check("Open the Manipulator with each game", edit.manipulator);
        break;
    }
    for (auto it = page_controls.rbegin(); it != page_controls.rend(); ++it)
        SetWindowPos(*it, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if (tabs) SetWindowPos(tabs, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    building_page = false;
    if (focus_id)
        if (HWND replacement = GetDlgItem(dialog_window, focus_id)) SetFocus(replacement);
}

void App::Win32Ui::buildSetup() {
    clearOptionsPage();
    dialog_actions.clear();
    dialog_changes.clear();
    while (HWND child = GetWindow(dialog_window, GW_CHILD)) DestroyWindow(child);
    setup_have = setup_new = setup_have_radio = setup_new_radio = setup_status = nullptr;

    const int page = app.setup_page;
    DragAcceptFiles(dialog_window, page == 1);
    const int height = page >= 2 ? kSetupTall : kSetupShort;
    RECT rect{}, client{};
    GetWindowRect(dialog_window, &rect);
    GetClientRect(dialog_window, &client);
    const int total_height = rect.bottom - rect.top + dialogPx(height) - client.bottom;
    MONITORINFO monitor{};
    monitor.cbSize = sizeof monitor;
    int y = rect.top;
    if (GetMonitorInfoW(MonitorFromWindow(dialog_window, MONITOR_DEFAULTTONEAREST), &monitor))
        y = std::clamp<int>(y, monitor.rcWork.top, std::max(monitor.rcWork.top, monitor.rcWork.bottom - total_height));
    SetWindowPos(dialog_window, nullptr, rect.left, y, rect.right - rect.left, total_height,
                 SWP_NOZORDER | SWP_NOACTIVATE);

    static constexpr const char* titles[] = {
        "Welcome to Super Furamicom", "Where are your games?", "Picture", "Sound", "Controls"
    };
    const int left = page == 0 ? 164 : 28;
    HWND title = dialogControl(L"STATIC", titles[page], SS_CENTERIMAGE, {left, 12, 410, 32});
    if (bold) SendMessageW(title, WM_SETFONT, reinterpret_cast<WPARAM>(bold), FALSE);
    if (page == 0) {
        dialogControl(L"STATIC", "", SS_ETCHEDVERT, {144, 0, 2, height - 49});
    } else {
        dialogControl(L"STATIC", "", SS_ETCHEDHORZ, {0, 54, kSetupWidth, 2});
    }
    HWND icon = dialogControl(L"STATIC", "", SS_ICON, {page == 0 ? 55 : 564, page == 0 ? 44 : 12, 32, 32});
    HICON app_icon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
    SendMessageW(icon, STM_SETICON, reinterpret_cast<WPARAM>(app_icon), 0);

    const auto radio = [&](const char* text, ui::Rect bounds, bool first, bool checked, std::function<void()> action) {
        const int id = next_dialog_id++;
        HWND button = dialogControl(L"BUTTON", text, BS_AUTORADIOBUTTON | WS_TABSTOP | (first ? WS_GROUP : 0), bounds, id);
        SendMessageW(button, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
        dialog_actions[id] = std::move(action);
        return button;
    };
    if (page == 0) {
        radio("Quick setup (recommended)", {left, 64, 400, 26}, true, !app.setup_custom,
              [this] { app.setup_custom = false; });
        radio("Custom setup", {left, 96, 400, 26}, false, app.setup_custom,
              [this] { app.setup_custom = true; });
    } else if (page == 1) {
        setup_have_radio = radio("Use a folder I already have", {left, 68, 470, 24}, true, app.setup_choice == 0,
                                 [this] { app.setup_choice = 0; });
        setup_new_radio = radio("Make a new folder", {left, 156, 470, 24}, false, app.setup_choice == 1,
                                [this] { app.setup_choice = 1; });
        const auto field = [&](const std::string& path, int top, DWORD group) {
            return dialogControl(L"EDIT", path, WS_TABSTOP | ES_AUTOHSCROLL | group,
                                 {left + 24, top, 420, 26}, next_dialog_id++, WS_EX_CLIENTEDGE);
        };
        setup_have = field(app.setup_have, 97, WS_GROUP);
        setup_new = field(app.setup_new, 185, 0);
        setup_status = dialogControl(L"STATIC", "", SS_NOPREFIX | SS_CENTERIMAGE, {left + 24, 126, 420, 22});
        setup_status_text.clear();
        setup_scan_after = 0;
        dialog_changes[setup_have] = [this] {
            app.setup_have = controlText(setup_have);
            app.setup_choice = 0;
            setup_scan_after = GetTickCount64() + 250;
        };
        dialog_changes[setup_new] = [this] {
            app.setup_new = controlText(setup_new);
            app.setup_choice = 1;
        };
        dialogButton("Browse...", {480, 97, 112, 26}, [this] {
            std::string path;
            if (app.nativePickFolder(path)) setText(setup_have, path);
        });
        dialogButton("Change...", {480, 185, 112, 26}, [this] {
            std::string path;
            if (app.nativePickFolder(path)) setText(setup_new, (std::filesystem::u8path(path) / "Games").u8string());
        });
    } else {
        const int id = next_dialog_id++;
        HWND advanced = dialogControl(L"BUTTON", "Show advanced settings", BS_AUTOCHECKBOX | WS_TABSTOP,
                                      {16, height - 39, 220, 28}, id);
        SendMessageW(advanced, BM_SETCHECK, app.edit.show_advanced ? BST_CHECKED : BST_UNCHECKED, 0);
        dialog_actions[id] = [this, advanced] {
            app.edit.show_advanced = SendMessageW(advanced, BM_GETCHECK, 0, 0) == BST_CHECKED;
            buildOptionsPage();
        };
    }
    dialogControl(L"STATIC", "", SS_ETCHEDHORZ, {0, height - 49, kSetupWidth, 2});
    HWND back = dialogButton("< Back", {328, height - 39, 88, 28}, [this] {
        if (app.setup_page > 0) {
            --app.setup_page;
            buildSetup();
        }
    }, page > 0);
    SetWindowLongPtrW(back, GWL_STYLE, GetWindowLongPtrW(back, GWL_STYLE) | WS_GROUP);
    setup_next = dialogButton(page == (app.setup_custom ? 4 : 1) ? "Finish" : "Next >",
                              {424, height - 39, 88, 28}, [this] {
        const int previous = app.setup_page;
        app.advanceSetup();
        if (app.dialog == Dialog::Setup && app.setup_page != previous) buildSetup();
    }, true, IDOK);
    dialogButton("Cancel", {520, height - 39, 88, 28}, [this] { app.cancelSetup(); }, true, IDCANCEL);
    if (page >= 2) buildOptionsPage();
    if (page == 1) refreshSetupFolders();
    SendMessageW(dialog_window, DM_SETDEFID, IDOK, 0);
    if (IsWindowVisible(dialog_window)) SetFocus(GetNextDlgTabItem(dialog_window, nullptr, FALSE));
}

void App::Win32Ui::refreshSetupFolders() {
    if (controlText(setup_have) != app.setup_have) {
        setText(setup_have, app.setup_have);
        setup_scan_after = 0;
    }
    if (app.setup_choice == 0 && GetTickCount64() >= setup_scan_after) app.countSetupFolder();
    const bool have = app.setup_choice == 0;
    SendMessageW(setup_have_radio, BM_SETCHECK, have ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(setup_new_radio, BM_SETCHECK, have ? BST_UNCHECKED : BST_CHECKED, 0);
    EnableWindow(setup_next, !(have ? app.setup_have : app.setup_new).empty());
    const std::string status = app.setupFolderStatus();
    if (status != setup_status_text) {
        setText(setup_status, status);
        setup_status_text = status;
    }
}

void App::Win32Ui::refreshDialog() {
    if (open_dialog == Dialog::Pause) {
        for (auto button : {pause_load, pause_reset, pause_power}) EnableWindow(button, !app.net.active());
    } else if (open_dialog == Dialog::Netplay) {
        const bool active = app.net.active();
        EnableWindow(net_host, app.in_game && !active);
        EnableWindow(net_join, app.in_game && !active);
        EnableWindow(net_disconnect, active);
        const std::string status = !app.in_game ? "Start the game first." : active ? app.net.status() : "Not connected.";
        if (status != net_status_text) {
            setText(net_status, status);
            net_status_text = status;
        }
    } else if (open_dialog == Dialog::Setup && app.setup_page == 1) {
        refreshSetupFolders();
    } else if (open_dialog == Dialog::Settings || open_dialog == Dialog::Setup) {
        for (const auto& [index, button] : binding_buttons) {
            const auto sc = index < 100 ? app.edit.keys[index] : app.edit.hotkeys[index - 100];
            const auto text = index == active_binding ? "press a key..." : SDL_GetScancodeName(sc);
            wchar_t current[64]{};
            GetWindowTextW(button, current, 64);
            if (utf8ToWide(text) != current) setText(button, text);
        }
    }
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
    lowerControl(game_box);
    lowerControl(folders_box);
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
        const bool empty = child == ui->empty_title || child == ui->empty_hint || child == ui->empty_path;
        const int background = empty ? COLOR_WINDOW : COLOR_BTNFACE;
        auto dc = reinterpret_cast<HDC>(wp);
        SetTextColor(dc, GetSysColor(empty ? COLOR_WINDOWTEXT : COLOR_BTNTEXT));
        SetBkColor(dc, GetSysColor(background));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(background));
    }
    }
    return DefWindowProcW(hwnd, event, wp, lp);
}

LRESULT CALLBACK App::Win32Ui::inputProc(HWND hwnd, UINT event, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data) {
    auto& ui = *reinterpret_cast<Win32Ui*>(data);
    const bool search_control = hwnd == ui.find || hwnd == ui.list;
    if (event == WM_KEYDOWN || event == WM_SYSKEYDOWN) {
        if (hwnd == ui.find && event == WM_KEYDOWN && wp == VK_RETURN) {
            if (!(lp & (1L << 30))) ui.pending.push_back(MPlay);
            return 0;
        }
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
        if (hwnd == ui.find && wp == VK_RETURN) return 0;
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
