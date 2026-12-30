// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>

#include <memory>
#include <string>
#include <vector>

#include "about.h"
#include "app/autostart.h"
#include "app/command_line.h"
#include "app/window.h"
#include "core/crash.h"
#include "core/log.h"
#include "core/server.h"
#include "core/text.h"

namespace {

constexpr wchar_t kPipe[] = L"\\\\.\\pipe\\" APP_SHORT_NAME_W L"-1";

std::vector<std::wstring> commandWords() {
    std::vector<std::wstring> words;
    int count = 0;
    wchar_t** all = CommandLineToArgvW(GetCommandLineW(), &count);
    for (int i = 1; all && i < count; ++i) words.emplace_back(all[i]);
    if (all) LocalFree(all);
    return words;
}

std::wstring dataFolder() {
    std::wstring folder;
    wchar_t* known = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &known))) {
        folder = known;
    } else {
        wchar_t temporary[MAX_PATH + 1] = {};
        GetTempPathW(MAX_PATH + 1, temporary);
        folder = temporary;
    }
    CoTaskMemFree(known);
    return folder + L"\\" APP_NAME_W;
}

std::string systemLine() {
    std::string line = "Windows";
    using Function = LONG(WINAPI*)(OSVERSIONINFOW*);
    const HMODULE library = GetModuleHandleW(L"ntdll.dll");
    const auto version = reinterpret_cast<Function>(
        reinterpret_cast<void*>(library ? GetProcAddress(library, "RtlGetVersion") : nullptr));
    OSVERSIONINFOW info{};
    info.dwOSVersionInfoSize = sizeof info;
    if (version && version(&info) == 0) {
        line += " " + std::to_string(info.dwMajorVersion) + "." + std::to_string(info.dwMinorVersion) + "." +
                std::to_string(info.dwBuildNumber);
    }
    HANDLE token = nullptr;
    TOKEN_ELEVATION elevation{};
    DWORD bytes = 0;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        GetTokenInformation(token, TokenElevation, &elevation, sizeof elevation, &bytes);
        CloseHandle(token);
    }
    return line + (elevation.TokenIsElevated ? ", with administrator rights." : ", without administrator rights.");
}

// The pipe that is there already belongs to this user, perhaps in another Windows session.
bool pipeIsOurs() {
    const HANDLE pipe = CreateFileW(kPipe, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                    SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_PIPE_BUSY;
    CloseHandle(pipe);
    return true;
}

int runWindow(HINSTANCE instance, app::Start start, const std::wstring& folder) {
    // The folder it was started in stays free, and nothing is looked for there.
    wchar_t system[MAX_PATH + 1] = {};
    if (GetSystemDirectoryW(system, MAX_PATH + 1) > 0) SetCurrentDirectoryW(system);

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    INITCOMMONCONTROLSEX controls{sizeof controls, ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);

    const auto log = std::make_shared<core::Log>(folder);
    const auto note = std::make_shared<core::DriverNote>(folder + L"\\driver-in-use.txt");

    app::Window window(instance, start, log);
    if (!window.create()) return core::kFailed;

    core::ServerOptions options;
    options.pipe = kPipe;
    options.program = APP_NAME;
    options.version = APP_VERSION;
    options.source = std::make_shared<core::RegistryDrivers>();
    options.changed = [&window] { window.serverChanged(); };
    options.log = log;
    options.note = note;
    core::Server server(options);

    core::Server::Started started = server.start();
    // The name is taken: by another copy of this program, or by one that is just ending.
    for (int i = 0; started == core::Server::Started::NameTaken && i < 40; ++i) {
        if (app::Window::findOther(start == app::Start::ByHand)) return core::kEndedWell;
        Sleep(100);
        started = server.start();
    }
    if (started != core::Server::Started::Yes) {
        const bool taken = started == core::Server::Started::NameTaken;
        const bool ours = taken && pipeIsOurs();
        if (ours && start != app::Start::ByHand) return core::kEndedWell;
        log->add(taken ? "Not started: the name of the pipe is taken." : "Not started: the pipe could not be made.");
        if (start == app::Start::ByHand) {
            MessageBoxW(nullptr,
                        ours    ? APP_NAME_W L" runs already, in another Windows session of yours."
                        : taken ? L"Another user of this computer, or another program, uses the name of the pipe of "
                                  APP_NAME_W L". It can run only once on a computer."
                                : L"The pipe for other programs could not be made. " APP_NAME_W L" does not start.",
                        APP_NAME_W, MB_OK | MB_ICONERROR);
        }
        log->flush(2000);
        return core::kFailed;
    }

    const char* how = start == app::Start::Serve         ? "started by another program"
                      : start == app::Start::WithWindows ? "started with Windows"
                                                         : "started by hand";
    log->add(std::string(APP_NAME " " APP_VERSION " " APP_STAGE ", ") + how + ". " + systemLine());
    std::wstring notice;
    for (const std::string& line : note->takeLast()) {
        const std::string sentence = "The last time the program did not end as it should. " + line;
        log->add(sentence);
        notice += (notice.empty() ? L"" : L"\r\n") + core::wide(sentence);
    }

    window.begin(server, notice);
    window.loop();

    server.stop();
    note->clearAll();
    const int code = server.exitCode();
    log->add("The program ends, exit code " + std::to_string(code) + ".");
    log->flush(2000);
    return code;
}

}  // namespace

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int) {
    const std::vector<std::wstring> words = commandWords();
    const std::wstring folder = dataFolder();
    core::watchForCrashes(core::Log::fileIn(folder));

    int code = core::kFailed;
    if (words.empty()) {
        code = runWindow(instance, app::Start::ByHand, folder);
    } else if (words.size() == 1 && words[0] == L"serve") {
        code = runWindow(instance, app::Start::Serve, folder);
    } else if (words.size() == 1 && words[0] == app::autostart::kWord) {
        code = runWindow(instance, app::Start::WithWindows, folder);
    } else {
        code = app::runCommand(words, folder);
    }
    // All is closed and written. The way out through ExitProcess would call into the DLL of
    // every driver once more, and one that hangs or crashes there would change the exit code.
    TerminateProcess(GetCurrentProcess(), static_cast<UINT>(code));
    return code;
}
