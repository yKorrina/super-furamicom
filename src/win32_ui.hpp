#pragma once

#include "app.hpp"

#include <windows.h>
#include <deque>

std::wstring utf8ToWide(const std::string& text);

struct App::Win32Ui {
    explicit Win32Ui(App& app);
    ~Win32Ui();
    bool init(HWND window);
    void setMenuVisible(bool show);
    bool sync();
    void dispatch();
    void invalidateLibrary() { rows_dirty = true; }
    void message(const std::string& title, const std::string& text);

private:
    enum ControlId { Find = 2000, List, EmptyFirst, EmptySecond };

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
};
