// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "core/front.h"

#include <windows.h>

#include <algorithm>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace core {

namespace {

BOOL CALLBACK collect(HWND window, LPARAM list) {
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    RECT area{};
    if (process == GetCurrentProcessId() && IsWindowVisible(window) && GetWindowRect(window, &area) &&
        !IsRectEmpty(&area)) {
        reinterpret_cast<std::vector<HWND>*>(list)->push_back(window);
    }
    return TRUE;
}

std::vector<HWND> ownWindows() {
    std::vector<HWND> windows;
    EnumWindows(collect, reinterpret_cast<LPARAM>(&windows));
    return windows;
}

// The one that sent the last input may choose the window in front. A mouse event that moves
// nothing and presses nothing makes this process that one.
void takeTurn() {
    INPUT input{};
    input.type = INPUT_MOUSE;
    SendInput(1, &input, sizeof input);
}

void bringForward(HWND window) {
    takeTurn();
    SetForegroundWindow(window);
    if (GetForegroundWindow() == window) return;
    // At least above the others, where it can be seen.
    constexpr UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS;
    SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, flags);
    SetWindowPos(window, HWND_NOTOPMOST, 0, 0, 0, 0, flags);
}

}  // namespace

void bringNextWindowForward() {
    std::vector<HWND> before = ownWindows();
    takeTurn();
    AllowSetForegroundWindow(ASFW_ANY);
    try {
        // A thread of its own: the driver may keep the calling one until its window is closed.
        std::thread([before = std::move(before)] {
            for (int i = 0; i < 60; ++i) {
                for (const HWND window : ownWindows()) {
                    if (std::find(before.begin(), before.end(), window) == before.end()) {
                        bringForward(window);
                        return;
                    }
                }
                Sleep(50);
            }
        }).detach();
    } catch (const std::system_error&) {
        // Then it opens where Windows puts it.
    }
}

}  // namespace core
