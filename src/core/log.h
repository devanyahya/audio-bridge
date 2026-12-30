// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// The program's own log, for people who look for a fault: two small files, the newer one and
// the one before it. A thread of its own writes them, so a slow disk holds up nobody.
// It is never used from a driver's callback.
//
// Nothing private goes in: paths into a user's folder lose the name of the user.

#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

namespace core {

class Log {
public:
    static constexpr size_t kFileBytes = 256 * 1024;  // of each of the two files
    static constexpr size_t kLineBytes = 1000;
    static constexpr int kLinesPerMinute = 300;       // more are counted, not written

    // `folder` is made when it is not there.
    explicit Log(std::wstring folder);
    ~Log();
    Log(const Log&) = delete;
    Log& operator=(const Log&) = delete;

    void add(std::string_view line);

    // Waits until all lines are in the file, or for `milliseconds`.
    void flush(uint32_t milliseconds);

    // Where the newer file of a log in `folder` is.
    static std::wstring fileIn(const std::wstring& folder) { return folder + L"\\log.txt"; }
    const std::wstring& file() const { return file_; }
    // Both files, the older one first.
    std::string text();

private:
    void run();
    void write(const std::string& lines);

    const std::wstring folder_;
    const std::wstring file_;
    const std::wstring older_;

    std::mutex lock_;
    std::condition_variable news_;
    std::condition_variable done_;
    std::string waiting_;
    bool writing_ = false;
    bool end_ = false;
    uint64_t minute_ = 0;
    int lines_ = 0;
    int left_ = 0;  // lines not written in this minute

    std::thread thread_;
};

// C:\Users\Somebody\x becomes C:\Users\...\x, whatever the name and wherever it stands.
std::string withoutUserNames(std::string_view text);

}  // namespace core
