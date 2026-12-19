#pragma once

#include "app.hpp"

#include <windows.h>
#include <deque>
#include <functional>
#include <map>

std::wstring utf8ToWide(const std::string& text);

struct App::Win32Ui {
    explicit Win32Ui(App& app);
    ~Win32Ui();
    bool init(HWND window);
    void setMenuVisible(bool show);
    bool sync();
    void dispatch();
    void invalidateLibrary() { rows_dirty = true; }
    bool hasModelessDialog() const;

private:
    enum ControlId { CrtPreset = 10, VideoOptions, Find = 2000, List, EmptyFirst, EmptySecond };

    static LRESULT CALLBACK windowProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    static LRESULT CALLBACK libraryProc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK inputProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    HWND control(const wchar_t* type, const wchar_t* title, DWORD style, int id = 0);
    void refreshMenu(HMENU popup);
    void refreshRows(bool update_filter = true);
    void refreshInfo();
    void refreshFolders();
    void refreshStatus();
    void layout();
    void updateFonts();
    static LRESULT CALLBACK dialogProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    static LRESULT CALLBACK dialogMessages(int, WPARAM, LPARAM);
    void syncDialog();
    void closeDialogWindow();
    void buildPause();
    void buildNetplay();
    void buildSettings();
    void buildOptionsPage();
    void clearOptionsPage();
    void updateSettingsTabs();
    void buildSetup();
    void refreshSetupFolders();
    void refreshDialog();
    HWND dialogControl(const wchar_t* type, const std::string& title, DWORD style,
                       ui::Rect r, int id = 0, DWORD ex_style = 0);
    HWND dialogButton(const std::string& text, ui::Rect r, std::function<void()> action,
                      bool enabled = true, int id = 0);
    int dialogPx(int n) const;

    App& app;
    HWND window = nullptr, library = nullptr;
    HMENU menu = nullptr;
    std::vector<HMENU> popups;
    HFONT regular = nullptr, bold = nullptr;
    HWND play = nullptr, open = nullptr, add = nullptr, settings = nullptr;
    HWND find_label = nullptr, find = nullptr, list = nullptr, status = nullptr;
    HWND empty_box = nullptr, empty_title = nullptr, empty_hint = nullptr, empty_path = nullptr;
    HWND empty_first = nullptr, empty_second = nullptr;
    HWND game_box = nullptr, game_title = nullptr;
    HWND game_keys[4]{}, game_values[4]{};
    HWND folders_box = nullptr, folders_add = nullptr, folders_refresh = nullptr;
    std::vector<HWND> folder_labels;
    std::vector<std::string> folders;
    std::deque<int> pending;
    std::string where, count_text, toast_text;
    float layout_scale = 0;
    bool rows_dirty = true, updating = false;
    bool attached = false, visible = false;

    static thread_local Win32Ui* message_hook_owner;
    HHOOK message_hook = nullptr;
    HWND dialog_window = nullptr, tabs = nullptr;
    HWND net_port = nullptr, net_address = nullptr, net_host = nullptr, net_join = nullptr;
    HWND net_disconnect = nullptr, net_status = nullptr, folder_list = nullptr;
    HWND pause_load = nullptr, pause_reset = nullptr, pause_power = nullptr;
    HWND setup_have = nullptr, setup_new = nullptr, setup_have_radio = nullptr, setup_new_radio = nullptr;
    HWND setup_status = nullptr, setup_next = nullptr;
    std::string setup_status_text;
    ULONGLONG setup_scan_after = 0;
    std::vector<HWND> page_controls;
    std::map<int, std::function<void()>> dialog_actions;
    std::map<HWND, std::function<void()>> sliders;
    std::map<HWND, std::function<void()>> dialog_changes;
    std::deque<int> pending_dialog;
    std::vector<std::pair<int, HWND>> binding_buttons;
    int active_binding = -1, next_dialog_id = 100, folder_sel = 0;
    bool building_page = false;
    float dialog_scale = 1.0f;
    Dialog open_dialog = Dialog::None;
    std::string dialog_title, dialog_text, net_status_text;
};
