// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// A server on a pipe of its own, with drivers of the test's choice and short times.

#pragma once

#include <windows.h>

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "core/server.h"
#include "fake_driver.h"

// Waits until something is true, at most so long.
inline bool soon(const std::function<bool()>& what, DWORD patience = 5000) {
    const ULONGLONG until = GetTickCount64() + patience;
    while (!what()) {
        if (GetTickCount64() >= until) return false;
        Sleep(5);
    }
    return true;
}

// A folder that is empty at first and gone at the end.
class TestFolder {
public:
    TestFolder() {
        static std::atomic<int> number{0};
        wchar_t temporary[MAX_PATH + 1] = {};
        GetTempPathW(MAX_PATH + 1, temporary);
        path = std::wstring(temporary) + L"core-tests-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
               std::to_wstring(++number);
        CreateDirectoryW(path.c_str(), nullptr);
    }
    ~TestFolder() {
        WIN32_FIND_DATAW found{};
        const HANDLE search = FindFirstFileW((path + L"\\*").c_str(), &found);
        if (search != INVALID_HANDLE_VALUE) {
            do {
                DeleteFileW((path + L"\\" + found.cFileName).c_str());
            } while (FindNextFileW(search, &found));
            FindClose(search);
        }
        RemoveDirectoryW(path.c_str());
    }
    TestFolder(const TestFolder&) = delete;
    TestFolder& operator=(const TestFolder&) = delete;

    std::wstring path;
};

inline std::wstring testPipe() {
    static std::atomic<int> number{0};
    return L"\\\\.\\pipe\\core-tests-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++number);
}

struct Bench {
    std::shared_ptr<FakeDrivers> drivers = std::make_shared<FakeDrivers>();
    core::ServerOptions options;
    std::unique_ptr<core::Server> server;

    Bench() {
        options.pipe = testPipe();
        options.program = "Test";
        options.version = "1.2.3";
        options.source = drivers;
        options.answerTime = 400;
        options.retryTime = 150;
        options.silenceTime = 60'000;  // the clock of a fake card stands still between ticks
    }
    ~Bench() {
        // Nothing may hang on after a test.
        for (auto& [name, plan] : drivers->plans) SetEvent(plan->letGo);
        if (server) server->stop();
        for (auto& [name, plan] : drivers->plans) {
            const std::shared_ptr<Plan> one = plan;
            soon([&] { return one->alive == 0; });
        }
    }
    bool start() {
        server = std::make_unique<core::Server>(options);
        return server->start() == core::Server::Started::Yes;
    }
    const std::wstring& pipe() const { return options.pipe; }
    core::Status status() const { return server->status(); }
};
