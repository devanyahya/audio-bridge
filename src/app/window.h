// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// The program's window, its icon in the notification area, and how long the program stays.
//
// The window exists from the start, hidden: a second start of the program finds it and asks
// it to show itself.

#pragma once

#include <windows.h>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "app/level_view.h"
#include "app/logo.h"
#include "core/log.h"
#include "core/server.h"

namespace app {

enum class Start {
    ByHand,       // shows the window
    WithWindows,  // only the icon in the notification area
    Serve,        // neither, and ends by itself when nobody reads any more
};

class Window {
public:
    Window(HINSTANCE instance, Start start, std::shared_ptr<core::Log> log);
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    bool create();
    // The server runs. `notice` is shown first, when it is not empty.
    void begin(core::Server& server, const std::wstring& notice);
    void loop();

    // From the server's thread.
    void serverChanged() const;

    // Looks for another copy of the program, and with `show` asks it for its window. False
    // when there is none, or when it is just ending.
    static bool findOther(bool show);

private:
    static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM w, LPARAM l);
    static LRESULT CALLBACK licenceProcedure(HWND window, UINT message, WPARAM w, LPARAM l);
    LRESULT handle(UINT message, WPARAM w, LPARAM l);

    HWND control(const wchar_t* type, const wchar_t* text, DWORD style, int id);
    void setLook();
    void layOut();
    void paint();
    int px(int size) const { return MulDiv(size, dpi_, 96); }

    void showWindow();
    void hideWindow();
    void refresh();
    void fillDrivers();
    std::wstring selected() const;
    std::wstring statusText() const;
    std::wstring errorText() const;
    void pressOpen(bool onlyOpen);
    void pressStart();
    void setIcon(bool there);
    void iconMenu(int x, int y);
    void quitByHand();
    void showLicence();
    void openLog();
    void copyLog();

    const HINSTANCE instance_;
    const Start start_;
    const std::shared_ptr<core::Log> log_;
    core::Server* server_ = nullptr;
    core::Status status_;
    std::shared_ptr<core::Levels> levels_;  // what the bars show
    std::wstring notice_;
    std::wstring dismissed_;  // open for others, but the user does not want to see it

    std::atomic<HWND> window_{nullptr};
    HWND licence_ = nullptr;
    HWND title_ = nullptr;
    HWND purpose_ = nullptr;
    HWND driversLabel_ = nullptr;
    HWND drivers_ = nullptr;
    HWND open_ = nullptr;
    HWND panel_ = nullptr;
    HWND startTick_ = nullptr;
    HWND statusLine_ = nullptr;
    HWND about_ = nullptr;
    HWND licenceButton_ = nullptr;
    HWND openLog_ = nullptr;
    HWND copyLog_ = nullptr;
    LevelView bars_;
    Logo logo_;
    HFONT font_ = nullptr;
    HFONT titleFont_ = nullptr;
    int dpi_ = 96;
    bool icon_ = false;       // the program wants its icon
    bool iconThere_ = false;  // Windows has taken it
    std::wstring iconText_;
    bool told_ = false;  // that the program stays in the notification area
};

}  // namespace app
