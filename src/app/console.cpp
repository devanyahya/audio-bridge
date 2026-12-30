// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "app/console.h"

#include <string>

#include "core/text.h"

namespace app {

Console::Console() {
    // Looked at before a console is joined, because joining may change the standard handles.
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    const HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        screen_ = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_EXISTING, 0, nullptr);
        DWORD mode = 0;
        if (GetConsoleMode(screen_, &mode)) SetConsoleMode(screen_, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }
    const auto choose = [this](HANDLE given) {
        const DWORD type = given && given != INVALID_HANDLE_VALUE ? GetFileType(given) : FILE_TYPE_UNKNOWN;
        if (type == FILE_TYPE_DISK || type == FILE_TYPE_PIPE) return Output{given, false};
        // Neither file nor pipe nor console: the output is thrown away on purpose.
        DWORD mode = 0;
        if (type == FILE_TYPE_CHAR && !GetConsoleMode(given, &mode)) return Output{given, false};
        return Output{screen_, true};
    };
    out_ = choose(out);
    err_ = choose(err);
    // The shell does not wait for a window program, so its prompt stands on this line already.
    if (out_.screen) write(out_, "\n");
}

Console::~Console() {
    if (screen_ != INVALID_HANDLE_VALUE) CloseHandle(screen_);
}

void Console::write(const Output& output, std::string_view utf8) {
    if (!output.handle || output.handle == INVALID_HANDLE_VALUE) return;
    DWORD count = 0;
    if (output.screen) {
        const std::wstring text = core::wide(utf8);
        WriteConsoleW(output.handle, text.data(), static_cast<DWORD>(text.size()), &count, nullptr);
    } else {
        WriteFile(output.handle, utf8.data(), static_cast<DWORD>(utf8.size()), &count, nullptr);
    }
}

void Console::print(std::string_view utf8) { write(out_, utf8); }
void Console::error(std::string_view utf8) { write(err_, utf8); }

bool Console::canRewrite(int lines) const {
    if (!out_.screen) return false;
    CONSOLE_SCREEN_BUFFER_INFO info{};
    DWORD mode = 0;
    return GetConsoleScreenBufferInfo(screen_, &info) && info.srWindow.Bottom - info.srWindow.Top > lines &&
           GetConsoleMode(screen_, &mode) && (mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
}

void Console::goUp(int lines) {
    if (lines > 0) print("\x1b[" + std::to_string(lines) + "A");
}

}  // namespace app
