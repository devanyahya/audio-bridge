// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "core/log.h"

#include <windows.h>

#include <chrono>
#include <cstdio>
#include <utility>

#include "core/text.h"

namespace core {

namespace {

std::string timeOfDay() {
    SYSTEMTIME time{};
    GetLocalTime(&time);
    char text[64] = {};
    std::snprintf(text, sizeof text, "%04u-%02u-%02u %02u:%02u:%02u.%03u  ", static_cast<unsigned>(time.wYear),
                  static_cast<unsigned>(time.wMonth), static_cast<unsigned>(time.wDay),
                  static_cast<unsigned>(time.wHour), static_cast<unsigned>(time.wMinute),
                  static_cast<unsigned>(time.wSecond), static_cast<unsigned>(time.wMilliseconds));
    return text;
}

// The file as it is. Another program may read or write it at the same time.
std::string readAll(const std::wstring& path) {
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    std::string text(Log::kFileBytes * 2, '\0');
    DWORD count = 0;
    if (!ReadFile(file, text.data(), static_cast<DWORD>(text.size()), &count, nullptr)) count = 0;
    CloseHandle(file);
    text.resize(count);
    return text;
}

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool isSlash(char c) { return c == '\\' || c == '/'; }

}  // namespace

std::string withoutUserNames(std::string_view text) {
    static constexpr std::string_view kUsers = "users";
    std::string out;
    size_t at = 0;
    while (at < text.size()) {
        bool here = isSlash(text[at]) && text.size() - at > kUsers.size() + 1 && isSlash(text[at + kUsers.size() + 1]);
        for (size_t i = 0; here && i < kUsers.size(); ++i) here = lower(text[at + 1 + i]) == kUsers[i];
        if (!here) {
            out += text[at++];
            continue;
        }
        const size_t name = at + kUsers.size() + 2;
        out += text.substr(at, kUsers.size() + 2);
        out += "...";
        // The name ends at the next slash, at a quotation mark, or with the text.
        at = name;
        while (at < text.size() && !isSlash(text[at]) && text[at] != '"') ++at;
    }
    return out;
}

Log::Log(std::wstring folder)
    : folder_(std::move(folder)), file_(fileIn(folder_)), older_(folder_ + L"\\log.old.txt") {
    CreateDirectoryW(folder_.c_str(), nullptr);
    thread_ = std::thread([this] { run(); });
}

Log::~Log() {
    {
        const std::lock_guard<std::mutex> guard(lock_);
        end_ = true;
    }
    news_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void Log::add(std::string_view line) {
    std::string clean = withoutUserNames(line.substr(0, kLineBytes));
    for (char& c : clean) {
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) c = ' ';
    }
    const std::string time = timeOfDay();
    const uint64_t minute = GetTickCount64() / 60'000;
    {
        const std::lock_guard<std::mutex> guard(lock_);
        if (minute != minute_) {
            if (left_ > 0) waiting_ += time + std::to_string(left_) + " lines were left out here.\r\n";
            minute_ = minute;
            lines_ = 0;
            left_ = 0;
        }
        if (lines_ >= kLinesPerMinute) {
            ++left_;
            return;
        }
        ++lines_;
        waiting_ += time;
        waiting_ += clean;
        waiting_ += "\r\n";
    }
    news_.notify_one();
}

void Log::flush(uint32_t milliseconds) {
    std::unique_lock<std::mutex> guard(lock_);
    done_.wait_for(guard, std::chrono::milliseconds(milliseconds), [this] { return waiting_.empty() && !writing_; });
}

std::string Log::text() {
    flush(1000);
    return readAll(older_) + readAll(file_);
}

void Log::run() {
    std::unique_lock<std::mutex> guard(lock_);
    for (;;) {
        news_.wait(guard, [this] { return end_ || !waiting_.empty(); });
        if (waiting_.empty()) return;
        const std::string lines = std::exchange(waiting_, {});
        writing_ = true;
        guard.unlock();
        write(lines);
        guard.lock();
        writing_ = false;
        done_.notify_all();
    }
}

// Opens the file anew each time. So it can be read, moved or deleted by anybody meanwhile, and
// a second copy of the program (the command line) can write into the same file.
void Log::write(const std::string& lines) {
    WIN32_FILE_ATTRIBUTE_DATA known{};
    if (GetFileAttributesExW(file_.c_str(), GetFileExInfoStandard, &known)) {
        const uint64_t size = static_cast<uint64_t>(known.nFileSizeHigh) << 32 | known.nFileSizeLow;
        if (size + lines.size() > kFileBytes) {
            MoveFileExW(file_.c_str(), older_.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    }
    const HANDLE file = CreateFileW(file_.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;  // no log is better than no program
    DWORD count = 0;
    // One minute is far less than a file can hold, but a full disk may have kept lines back.
    const size_t size = lines.size() < kFileBytes ? lines.size() : kFileBytes;
    WriteFile(file, lines.data(), static_cast<DWORD>(size), &count, nullptr);
    CloseHandle(file);
}

}  // namespace core
