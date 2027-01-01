// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// core_tests            runs all tests
// core_tests word       runs those with this word in their name
//
// A test whose name begins with long_ runs only when the word is in its name.

#include <windows.h>
#include <shellapi.h>

#include <cstdio>
#include <cstring>
#include <exception>
#include <string>
#include <vector>

#include "check.h"

// In test_crash.cpp: a copy of this program that is to be taken down by a driver.
int childMain(const std::vector<std::wstring>& words);
// In test_play.cpp: one that plays until it is killed.
int playerMain(const std::wstring& pipe);

int main(int count, char** words) {
    if (count > 1 && std::strcmp(words[1], "--child") == 0) {
        int wideCount = 0;
        wchar_t** wideWords = CommandLineToArgvW(GetCommandLineW(), &wideCount);
        std::vector<std::wstring> all(wideWords + 2, wideWords + wideCount);
        TerminateProcess(GetCurrentProcess(), static_cast<UINT>(childMain(all)));
    }
    if (count > 2 && std::strcmp(words[1], "--player") == 0) {
        const std::string pipe = words[2];
        return playerMain(std::wstring(pipe.begin(), pipe.end()));
    }
    const char* wanted = count > 1 ? words[1] : "";
    int run = 0;
    int bad = 0;
    for (const check::Test& test : check::tests()) {
        if (!std::strstr(test.name, wanted)) continue;
        if (*wanted == '\0' && std::strncmp(test.name, "long_", 5) == 0) continue;
        std::printf("%s\n", test.name);
        std::fflush(stdout);
        const int before = check::failures();
        try {
            test.run();
        } catch (const check::Stop&) {
        } catch (const std::exception& problem) {
            check::that(false, problem.what(), test.name, 0);
        }
        ++run;
        if (check::failures() > before) ++bad;
    }
    std::printf("\n%d tests, %d of them not good\n", run, bad);
    std::fflush(stdout);
    // Without the way out through the DLLs that were loaded, as the program does it.
    TerminateProcess(GetCurrentProcess(), bad > 0 || run == 0 ? 1 : 0);
    return 1;
}
