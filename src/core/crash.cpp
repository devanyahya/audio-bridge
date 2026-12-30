// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "core/crash.h"

#include <windows.h>
#include <psapi.h>

#include <cwchar>
#include <utility>

#include "core/log.h"

namespace core {

namespace {

wchar_t crashLog[MAX_PATH * 2] = {};

// The memory of the process may be broken here. So: no memory is taken, nothing of the
// program is used, only a few calls into Windows.
LONG WINAPI lastWords(EXCEPTION_POINTERS* what) {
    static LONG entered = 0;
    if (InterlockedExchange(&entered, 1) != 0) {
        Sleep(INFINITE);  // another thread is at it already and ends the process
    }
    const EXCEPTION_RECORD* record = what ? what->ExceptionRecord : nullptr;
    void* address = record ? record->ExceptionAddress : nullptr;

    // The file the code was in, by the name of its mapping: this takes no lock of the loader,
    // which the crashed thread may hold.
    wchar_t path[MAX_PATH * 2] = {};
    const wchar_t* module = L"unknown code";
    ULONG_PTR offset = reinterpret_cast<ULONG_PTR>(address);
    MEMORY_BASIC_INFORMATION memory{};
    if (address && VirtualQuery(address, &memory, sizeof memory) != 0 && memory.Type == MEM_IMAGE &&
        K32GetMappedFileNameW(GetCurrentProcess(), address, path, MAX_PATH * 2 - 1) != 0) {
        module = path;
        for (const wchar_t* c = path; *c != L'\0'; ++c) {
            if (*c == L'\\') module = c + 1;
        }
        offset -= reinterpret_cast<ULONG_PTR>(memory.AllocationBase);
    }

    SYSTEMTIME time{};
    GetLocalTime(&time);
    char line[1025] = {};  // the most wsprintf writes
    const int length = wsprintfA(
        line, "%04u-%02u-%02u %02u:%02u:%02u.%03u  Crash: exception %08lX in %.100ls at %08lX%08lX. The program ends.\r\n",
        time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond, time.wMilliseconds,
        record ? record->ExceptionCode : 0ul, module, static_cast<unsigned long>(static_cast<ULONGLONG>(offset) >> 32),
        static_cast<unsigned long>(offset & 0xFFFFFFFFu));
    if (length > 0 && crashLog[0] != L'\0') {
        const HANDLE file =
            CreateFileW(crashLog, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            DWORD count = 0;
            WriteFile(file, line, static_cast<DWORD>(length), &count, nullptr);
            CloseHandle(file);
        }
    }
    TerminateProcess(GetCurrentProcess(), kCrashed);
    return EXCEPTION_EXECUTE_HANDLER;
}

}  // namespace

void watchForCrashes(const std::wstring& logFile) {
    if (logFile.size() < sizeof crashLog / sizeof crashLog[0]) std::wmemcpy(crashLog, logFile.c_str(), logFile.size() + 1);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);  // no box that waits for somebody to press it
    SetUnhandledExceptionFilter(lastWords);
}

DriverNote::DriverNote(std::wstring file) : file_(std::move(file)) {}

std::vector<std::string> DriverNote::takeLast() {
    std::vector<std::string> result;
    const std::lock_guard<std::mutex> guard(lock_);
    const HANDLE file = CreateFileW(file_.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return result;
    std::string text(16 * 1024, '\0');
    DWORD count = 0;
    if (!ReadFile(file, text.data(), static_cast<DWORD>(text.size()), &count, nullptr)) count = 0;
    CloseHandle(file);
    DeleteFileW(file_.c_str());
    text.resize(count);
    size_t at = 0;
    while (at < text.size()) {
        const size_t end = text.find('\n', at);
        if (end == std::string::npos) break;  // not written to its end
        if (end > at) result.push_back(text.substr(at, end - at));
        at = end + 1;
    }
    return result;
}

void DriverNote::set(uint64_t session, const std::string& driver, const std::string& doing) {
    std::string text = "The driver \"" + driver + "\" " + doing + ".";
    for (char& c : text) {
        if (c == '\n' || c == '\r') c = ' ';
    }
    const std::lock_guard<std::mutex> guard(lock_);
    std::erase_if(lines_, [session](const Line& line) { return line.session == session; });
    lines_.push_back({session, std::move(text)});
    write();
}

void DriverNote::clear(uint64_t session) {
    const std::lock_guard<std::mutex> guard(lock_);
    if (std::erase_if(lines_, [session](const Line& line) { return line.session == session; }) > 0) write();
}

void DriverNote::clearAll() {
    const std::lock_guard<std::mutex> guard(lock_);
    lines_.clear();
    write();
}

void DriverNote::write() const {
    if (lines_.empty()) {
        DeleteFileW(file_.c_str());
        return;
    }
    std::string text;
    for (const Line& line : lines_) text += line.text + "\n";
    const HANDLE file = CreateFileW(file_.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                    CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD count = 0;
    // What Windows has taken stays when the process dies. Only a power cut would lose it.
    WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &count, nullptr);
    CloseHandle(file);
}

}  // namespace core
