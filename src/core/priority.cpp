// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "core/priority.h"

namespace core {

namespace {
template <typename Function>
Function find(HMODULE library, const char* name) {
    return reinterpret_cast<Function>(reinterpret_cast<void*>(GetProcAddress(library, name)));
}
}  // namespace

SoundPriority::SoundPriority() {
    // Loaded by hand and only from the folder of Windows: a program folder may hold any file of this name.
    library_ = LoadLibraryExW(L"avrt.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (library_) {
        using Set = HANDLE(WINAPI*)(LPCWSTR, LPDWORD);
        DWORD index = 0;
        if (const auto set = find<Set>(library_, "AvSetMmThreadCharacteristicsW")) task_ = set(L"Pro Audio", &index);
    }
    if (task_) return;
    error_ = GetLastError();
    // The service may be switched off. This is less, but better than nothing.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
}

SoundPriority::~SoundPriority() {
    if (task_) {
        using Revert = BOOL(WINAPI*)(HANDLE);
        if (const auto revert = find<Revert>(library_, "AvRevertMmThreadCharacteristics")) revert(task_);
    }
    if (library_) FreeLibrary(library_);
}

std::string SoundPriority::words() const {
    if (byService()) return "The thread for the sound has its priority from Windows (Pro Audio).";
    return "Windows gave the thread for the sound no priority of its own (error " + std::to_string(error_) +
           "). It runs at a somewhat higher one than others.";
}

}  // namespace core
