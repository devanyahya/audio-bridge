// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "app/autostart.h"

#include <windows.h>

#include <string>

#include "about.h"

namespace app::autostart {

namespace {

constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

std::wstring command() {
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    return L"\"" + path + L"\" " + kWord;
}

}  // namespace

bool isOn() {
    // Only when it names this very file: a copy that was moved away does not count.
    std::wstring value(32768, L'\0');
    auto bytes = static_cast<DWORD>(value.size() * sizeof(wchar_t));
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, APP_NAME_W, RRF_RT_REG_SZ, nullptr, value.data(), &bytes) !=
        ERROR_SUCCESS) {
        return false;
    }
    value.resize(bytes / sizeof(wchar_t));
    while (!value.empty() && value.back() == L'\0') value.pop_back();
    return CompareStringOrdinal(value.c_str(), -1, command().c_str(), -1, TRUE) == CSTR_EQUAL;
}

bool set(bool on) {
    if (on) {
        const std::wstring value = command();
        return RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, APP_NAME_W, REG_SZ, value.c_str(),
                               static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
    }
    const LSTATUS result = RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, APP_NAME_W);
    return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
}

}  // namespace app::autostart
