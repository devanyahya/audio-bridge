// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// The core of the program with the ASIO SDK's sample driver behind it, taken from its DLL
// beside this file. For trying readers, the examples among them, on a computer without a
// sound card of this kind. Not a part of the program.
//
//     sample_server NAME [seconds]      serves \\.\pipe\NAME-1, 60 seconds when not told

#include <windows.h>
#include <shellapi.h>

#include <cstdio>
#include <cwchar>
#include <memory>
#include <string>

#include "core/server.h"
#include "dll_driver.h"

int main() {
    int count = 0;
    wchar_t** words = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!words || count < 2) {
        std::puts("sample_server NAME [seconds]");
        return 2;
    }
    const long seconds = count > 2 ? std::wcstol(words[2], nullptr, 10) : 60;
    core::ServerOptions options;
    options.pipe = L"\\\\.\\pipe\\" + std::wstring(words[1]) + L"-1";
    options.program = "Sample server";
    options.version = "0";
    // {188135E1-D565-11D2-854F-00A0C99F5D19}, from asiosmpl.cpp
    options.source = std::make_shared<DllDriver>(
        "ASIO Sample", besideThisProgram(SAMPLE_DRIVER),
        CLSID{0x188135e1, 0xd565, 0x11d2, {0x85, 0x4f, 0x00, 0xa0, 0xc9, 0x9f, 0x5d, 0x19}});
    core::Server server(options);
    if (server.start() != core::Server::Started::Yes) {
        std::puts("The pipe could not be made.");
        return 1;
    }
    std::printf("Serving for %ld seconds.\n", seconds);
    std::fflush(stdout);
    Sleep(static_cast<DWORD>(seconds) * 1000);
    server.stop();
    return server.exitCode();
}
