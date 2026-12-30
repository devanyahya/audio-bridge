// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// The finished program from outside: started as people and as other programs start it.
//
//     program_tests path\to\the.exe
//
// It uses the real name of the pipe. When the program runs already, each test waits until
// the name is free. Not free for ten minutes: passed over, with exit code 77. The tests open
// no driver themselves.

#include <windows.h>
#include <shellapi.h>

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "about.h"
#include "check.h"
#include "pipe_reader.h"

namespace {

constexpr wchar_t kPipe[] = L"\\\\.\\pipe\\" APP_SHORT_NAME_W L"-1";
std::wstring program;

class Process {
public:
    // Without a console, without handles, in a folder that has nothing to do with it.
    explicit Process(const std::wstring& words, HANDLE output = nullptr, WORD show = SW_HIDE) {
        std::wstring line = L"\"" + program + L"\" " + words;
        wchar_t folder[MAX_PATH + 1] = {};
        GetTempPathW(MAX_PATH + 1, folder);
        STARTUPINFOW start{};
        start.cb = sizeof start;
        start.dwFlags = STARTF_USESHOWWINDOW;
        start.wShowWindow = show;
        if (output) {
            start.dwFlags |= STARTF_USESTDHANDLES;
            start.hStdOutput = output;
            start.hStdError = output;
        }
        CHECK(CreateProcessW(nullptr, line.data(), nullptr, nullptr, output != nullptr, DETACHED_PROCESS, nullptr,
                             folder, &start, &info_));
    }
    ~Process() {
        if (!info_.hProcess) return;
        if (WaitForSingleObject(info_.hProcess, 0) != WAIT_OBJECT_0) TerminateProcess(info_.hProcess, 98);
        CloseHandle(info_.hThread);
        CloseHandle(info_.hProcess);
    }
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;

    bool runs() const { return WaitForSingleObject(info_.hProcess, 0) == WAIT_TIMEOUT; }
    DWORD id() const { return info_.dwProcessId; }
    // The exit code, or -1 when it still runs after so long.
    long long ends(DWORD patience) const {
        if (WaitForSingleObject(info_.hProcess, patience) != WAIT_OBJECT_0) return -1;
        DWORD code = 0;
        GetExitCodeProcess(info_.hProcess, &code);
        return code;
    }

private:
    PROCESS_INFORMATION info_{};
};

struct Search {
    DWORD process = 0;
    HWND found = nullptr;
};

// A window of the process that can be seen.
HWND visibleWindow(const Process& process) {
    Search search{process.id(), nullptr};
    EnumWindows(
        [](HWND window, LPARAM data) -> BOOL {
            auto* wanted = reinterpret_cast<Search*>(data);
            DWORD owner = 0;
            GetWindowThreadProcessId(window, &owner);
            if (owner != wanted->process || !IsWindowVisible(window)) return TRUE;
            wanted->found = window;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.found;
}

bool soon(const std::function<bool()>& what, DWORD patience) {
    const ULONGLONG until = GetTickCount64() + patience;
    while (!what()) {
        if (GetTickCount64() >= until) return false;
        Sleep(20);
    }
    return true;
}

// Nobody has the pipe. A copy that is just ending has a moment for it.
bool nameIsFree() {
    PipeReader already;
    return !already.connect(kPipe, 0) && already.error() == ERROR_FILE_NOT_FOUND;
}

std::string outputOf(const std::wstring& words, long long& code) {
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    HANDLE from = nullptr;
    HANDLE to = nullptr;
    CreatePipe(&from, &to, &inherit, 0);
    SetHandleInformation(from, HANDLE_FLAG_INHERIT, 0);
    const Process process(words, to);
    CloseHandle(to);
    std::string text;
    char part[4096];
    DWORD count = 0;
    while (ReadFile(from, part, sizeof part, &count, nullptr) && count > 0) text.append(part, count);
    CloseHandle(from);
    code = process.ends(5000);
    return text;
}

}  // namespace

TEST(program_command_line) {
    long long code = -1;
    outputOf(L"list", code);
    CHECK(code == 0);
    const std::string help = outputOf(L"help", code);
    CHECK(code == 0 && help.find(APP_NAME " " APP_VERSION " " APP_STAGE) == 0);
    CHECK(help.find("Opens your sound card through its ASIO\xC2\xAE driver.") != std::string::npos);
    CHECK(help.find("ASIO is a registered trademark of Steinberg Media Technologies GmbH.") != std::string::npos);
    for (const wchar_t* words : {L"nonsense", L"serve now", L"list all", L"levels", L"save \"x\"",
                                 L"save x y.wav --channels 0", L"save x y.wav --seconds -1", L"save x y.wav --channels"}) {
        outputOf(words, code);
        CHECK(code == 2);
    }
    const std::string nobody = outputOf(L"levels \"No such driver\"", code);
    CHECK(code == 1 && nobody.find("There is no driver \"No such driver\"") != std::string::npos);
}

TEST(program_serve_ends_when_nobody_reads) {
    const ULONGLONG start = GetTickCount64();
    const Process first(L"serve");
    PipeReader reader;
    REQUIRE(reader.connect(kPipe));
    REQUIRE(reader.hears("hello"));
    CHECK(reader.field("program") == APP_NAME && reader.field("version") == APP_VERSION);
    CHECK(!visibleWindow(first));

    // A second one of the same kind is not needed.
    CHECK(Process(L"serve").ends(3000) == 0);
    CHECK(first.runs());

    // A reader keeps it, also when it asks for nothing.
    while (GetTickCount64() - start < 36'000) Sleep(200);
    CHECK(first.runs());
    REQUIRE(reader.asks(R"({"do":"status"})", "closed"));
    reader.leave();
    const ULONGLONG left = GetTickCount64();
    CHECK(first.ends(40'000) == 0);
    const ULONGLONG passed = GetTickCount64() - left;
    std::printf("    ended after %.1f seconds\n", static_cast<double>(passed) / 1000);
    CHECK(passed >= 29'000 && passed <= 34'000);
}

TEST(program_serve_shows_its_window_when_asked) {
    const Process first(L"serve");
    PipeReader reader;
    REQUIRE(reader.connect(kPipe) && reader.hears("hello"));
    CHECK(!visibleWindow(first));

    const Process byHand(L"", nullptr, SW_SHOWNORMAL);
    CHECK(byHand.ends(8000) == 0);
    REQUIRE(soon([&] { return visibleWindow(first) != nullptr; }, 3000));
    reader.leave();
    // While the window is there it does not end by itself.
    Sleep(33'000);
    CHECK(first.runs());
    PostMessageW(visibleWindow(first), WM_CLOSE, 0, 0);
    CHECK(first.ends(5000) == 0);  // nobody has read for long enough already
}

TEST(program_by_hand_ends_with_its_window) {
    const Process first(L"", nullptr, SW_SHOWNORMAL);
    REQUIRE(soon([&] { return visibleWindow(first) != nullptr; }, 8000));
    CHECK(Process(L"serve").ends(3000) == 0);
    {
        PipeReader reader;
        REQUIRE(reader.connect(kPipe) && reader.hears("hello"));
        PostMessageW(visibleWindow(first), WM_CLOSE, 0, 0);
        CHECK(soon([&] { return visibleWindow(first) == nullptr; }, 3000));
        CHECK(reader.asks(R"({"do":"status"})", "closed"));  // it stays for its reader
        CHECK(Process(L"").ends(8000) == 0);
        CHECK(soon([&] { return visibleWindow(first) != nullptr; }, 3000));
    }
    Sleep(300);
    PostMessageW(visibleWindow(first), WM_CLOSE, 0, 0);
    CHECK(first.ends(5000) == 0);
}

int main() {
    int count = 0;
    wchar_t** words = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!words || count < 2) return 2;
    program = words[1];
    for (wchar_t& c : program) {
        if (c == L'/') c = L'\\';
    }
    int bad = 0;
    for (const check::Test& test : check::tests()) {
        std::printf("%s\n", test.name);
        std::fflush(stdout);
        if (!nameIsFree()) {
            std::puts("    the program runs already, waiting for its end");
            std::fflush(stdout);
            // Asked rarely: asking is a visit of a reader, which keeps the other one alive.
            if (!soon([] { Sleep(40'000); return nameIsFree(); }, 600'000)) {
                std::puts("    passed over");
                return bad > 0 ? 1 : 77;
            }
        }
        const int before = check::failures();
        try {
            test.run();
        } catch (const check::Stop&) {
        }
        if (check::failures() > before) ++bad;
    }
    std::printf("\n%d tests, %d of them not good\n", static_cast<int>(check::tests().size()), bad);
    return bad > 0 ? 1 : 0;
}
