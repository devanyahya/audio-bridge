// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "dll_driver.h"

#include <utility>

DllDriver::DllDriver(std::string name, std::wstring dll, const CLSID& id)
    : name_(std::move(name)), dll_(std::move(dll)), id_(id) {}

core::DriverList DllDriver::list() {
    core::DriverList result;
    result.names.push_back(name_);
    return result;
}

HRESULT DllDriver::create(const std::string& name, IASIO** driver) {
    *driver = nullptr;
    if (name != name_) return REGDB_E_CLASSNOTREG;
    const HMODULE library = LoadLibraryExW(dll_.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!library) return HRESULT_FROM_WIN32(GetLastError());
    using Function = HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, void**);
    const auto get =
        reinterpret_cast<Function>(reinterpret_cast<void*>(GetProcAddress(library, "DllGetClassObject")));
    if (!get) return HRESULT_FROM_WIN32(GetLastError());
    IClassFactory* factory = nullptr;
    HRESULT result = get(id_, IID_IClassFactory, reinterpret_cast<void**>(&factory));
    if (FAILED(result)) return result;
    result = factory->CreateInstance(nullptr, id_, reinterpret_cast<void**>(driver));
    factory->Release();
    return result;
}

std::wstring besideThisProgram(const std::wstring& file) {
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    return path.substr(0, path.find_last_of(L'\\') + 1) + file;
}
