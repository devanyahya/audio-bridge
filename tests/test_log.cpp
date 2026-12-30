// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include <string>

#include "bench.h"
#include "check.h"
#include "core/log.h"

namespace {
uint64_t sizeOf(const std::wstring& file) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &data)) return 0;
    return static_cast<uint64_t>(data.nFileSizeHigh) << 32 | data.nFileSizeLow;
}
bool has(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }
}  // namespace

TEST(log_writes_lines) {
    const TestFolder folder;
    {
        core::Log log(folder.path);
        log.add("first");
        log.add("two\r\nin one\x01");
        log.flush(2000);
        CHECK(sizeOf(log.file()) > 0);
        const std::string text = log.text();
        CHECK(has(text, "  first\r\n"));
        CHECK(has(text, "  two  in one \r\n"));
        CHECK(text[4] == '-' && text[10] == ' ' && text[13] == ':');
        log.add("last");
    }
    // What was still waiting at the end is there, and the next log goes on in the same file.
    core::Log next(folder.path);
    next.add("again");
    const std::string text = next.text();
    CHECK(has(text, "first") && has(text, "last") && has(text, "again"));
}

TEST(log_makes_its_folder) {
    const TestFolder folder;
    const std::wstring inside = folder.path + L"\\Inside";
    {
        core::Log log(inside);
        log.add("here");
    }
    CHECK(sizeOf(core::Log::fileIn(inside)) > 0);
    DeleteFileW(core::Log::fileIn(inside).c_str());
    RemoveDirectoryW(inside.c_str());
}

TEST(log_stays_small) {
    const TestFolder folder;
    // More than both files can hold. A new Log each time, because one alone writes only so much a minute.
    for (int run = 0; run < 4; ++run) {
        core::Log log(folder.path);
        for (int i = 0; i < 250; ++i) log.add(std::to_string(run) + " " + std::string(2000, 'x'));
    }
    const uint64_t newer = sizeOf(folder.path + L"\\log.txt");
    const uint64_t older = sizeOf(folder.path + L"\\log.old.txt");
    CHECK(newer > 0 && newer <= core::Log::kFileBytes);
    CHECK(older > 0 && older <= core::Log::kFileBytes);
    WIN32_FIND_DATAW found{};
    const HANDLE search = FindFirstFileW((folder.path + L"\\*.txt").c_str(), &found);
    int files = 0;
    if (search != INVALID_HANDLE_VALUE) {
        do ++files;
        while (FindNextFileW(search, &found));
        FindClose(search);
    }
    CHECK(files == 2);
}

TEST(log_is_not_flooded) {
    const TestFolder folder;
    core::Log log(folder.path);
    for (int i = 0; i < 100'000; ++i) log.add("the same again");
    // At most two minutes begin while this runs.
    CHECK(sizeOf(log.file()) < 2 * core::Log::kLinesPerMinute * 60);
}

TEST(log_names_no_user) {
    CHECK(core::withoutUserNames("C:\\Users\\Some Body\\AppData\\x.dll") == "C:\\Users\\...\\AppData\\x.dll");
    CHECK(core::withoutUserNames("in c:/users/me/x and D:\\USERS\\YOU~1\\y") == "in c:/users/.../x and D:\\USERS\\...\\y");
    CHECK(core::withoutUserNames("\"C:\\Users\\Me\" is") == "\"C:\\Users\\...\" is");
    CHECK(core::withoutUserNames("C:\\Users\\Me") == "C:\\Users\\...");
    CHECK(core::withoutUserNames("C:\\Users\\") == "C:\\Users\\...");
    CHECK(core::withoutUserNames("C:\\Windows\\x, users\\y") == "C:\\Windows\\x, users\\y");
    CHECK(core::withoutUserNames("").empty());
}
