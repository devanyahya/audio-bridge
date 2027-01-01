// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// What the program's window says, read from the window itself. It stays hidden.

#include <windows.h>
#include <commctrl.h>

#include <cstdio>
#include <memory>
#include <string>

#include "about.h"
#include "app/window.h"
#include "bench.h"
#include "check.h"
#include "core/log.h"
#include "pipe_reader.h"

namespace {

// All texts of the window, one line each.
std::wstring textsOf(HWND window) {
    std::wstring all;
    EnumChildWindows(
        window,
        [](HWND child, LPARAM data) -> BOOL {
            wchar_t text[1000] = {};
            GetWindowTextW(child, text, 1000);
            *reinterpret_cast<std::wstring*>(data) += std::wstring(text) + L"\n";
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&all));
    return all;
}

HWND windowOfThisThread() {
    HWND found = nullptr;
    EnumThreadWindows(
        GetCurrentThreadId(),
        [](HWND window, LPARAM data) -> BOOL {
            wchar_t name[100] = {};
            GetClassNameW(window, name, 100);
            if (std::wstring(name) != APP_SHORT_NAME_W L".Window") return TRUE;
            *reinterpret_cast<HWND*>(data) = window;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&found));
    return found;
}

}  // namespace

TEST(window_says_who_plays) {
    const TestFolder folder;
    Bench bench;
    const auto plan = bench.drivers->add("A");
    app::Window window(GetModuleHandleW(nullptr), app::Start::Serve, std::make_shared<core::Log>(folder.path));
    REQUIRE(window.create());
    bench.options.changed = [&window] { window.serverChanged(); };
    REQUIRE(bench.start());
    window.begin(*bench.server, L"");
    const HWND handle = windowOfThisThread();
    REQUIRE(handle != nullptr);
    const auto says = [&](const wchar_t* part) {
        return soon([&] {
            MSG message;
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
            return textsOf(handle).find(part) != std::wstring::npos;
        }, 2000);
    };
    CHECK(says(L"No driver is open.\r\nPrograms connected: 0"));

    PipeReader reader(bench.pipe());
    REQUIRE(reader.hears("hello") && reader.asks(R"({"do":"open","driver":"A"})", "opened"));
    CHECK(says(L"latency 300 frames (6.2 ms)\r\nPrograms connected: 1, using the driver: 1"));  // nothing of outputs
    PipeReader player(bench.pipe());
    REQUIRE(player.hears("hello") && player.asks(R"({"do":"open","driver":"A","outputs":true})", "opened"));
    CHECK(says(L"The outputs are open. Programs that play: 0\r\nPrograms connected: 2, using the driver: 2"));
    REQUIRE(player.asks(R"({"do":"play","channels":[0]})", "playing"));
    CHECK(says(L"The outputs are open. Programs that play: 1\r\n"));
    player.leave();
    CHECK(says(L"The outputs are open. Programs that play: 0\r\nPrograms connected: 1, using the driver: 1"));
    CHECK(!IsWindowVisible(handle));
    bench.server->stop();  // before the window goes that it tells what has changed
}

int main() {
    INITCOMMONCONTROLSEX controls{sizeof controls, ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    for (const check::Test& test : check::tests()) {
        std::printf("%s\n", test.name);
        try {
            test.run();
        } catch (const check::Stop&) {
        }
    }
    std::printf("\n%d not good\n", check::failures());
    return check::failures() > 0 ? 1 : 0;
}
