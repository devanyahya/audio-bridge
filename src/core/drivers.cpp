// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "core/drivers.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <utility>

#include "core/text.h"

namespace core {

namespace {

constexpr DWORD kMostEntries = 1000;

class Key {
public:
    Key() = default;
    ~Key() {
        if (key_) RegCloseKey(key_);
    }
    Key(const Key&) = delete;
    Key& operator=(const Key&) = delete;

    bool open(HKEY parent, const std::wstring& path, REGSAM view) {
        return RegOpenKeyExW(parent, path.c_str(), 0, KEY_READ | view, &key_) == ERROR_SUCCESS;
    }

    // The names of the keys below. One that cannot be read is passed over.
    std::vector<std::wstring> names() const {
        std::vector<std::wstring> result;
        for (DWORD index = 0; index < kMostEntries; ++index) {
            wchar_t name[kLongestName + 1] = {};
            DWORD length = static_cast<DWORD>(std::size(name));
            const LSTATUS status = RegEnumKeyExW(key_, index, name, &length, nullptr, nullptr, nullptr, nullptr);
            if (status == ERROR_NO_MORE_ITEMS) break;
            if (status == ERROR_SUCCESS) result.emplace_back(name, length);
        }
        return result;
    }

    enum class Text { Good, Missing, TooLong };

    // A text value; variables like %SystemRoot% are filled in. A value of another type counts as missing.
    Text text(const wchar_t* name, std::wstring& result) const {
        wchar_t value[2048] = {};
        DWORD bytes = sizeof value;
        result.clear();
        const LSTATUS status = RegGetValueW(key_, nullptr, name, RRF_RT_REG_SZ, nullptr, value, &bytes);
        if (status == ERROR_MORE_DATA) return Text::TooLong;
        if (status != ERROR_SUCCESS || value[0] == L'\0') return Text::Missing;
        result = value;
        return Text::Good;
    }

    HKEY get() const { return key_; }

private:
    HKEY key_ = nullptr;
};

// A name as it stands in the log.
std::string shown(const std::string& name) {
    const std::wstring all = wide(name);
    return "\"" + (all.size() > 60 ? narrow(all.substr(0, 60)) + "..." : name) + "\"";
}

// True when the file is a DLL for 32-bit programs for certain. Reads only its first bytes.
bool isFor32Bit(const std::wstring& path) {
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    uint8_t start[64] = {};
    uint8_t head[6] = {};
    DWORD count = 0;
    bool result = false;
    if (ReadFile(file, start, sizeof start, &count, nullptr) && count == sizeof start && start[0] == 'M' &&
        start[1] == 'Z') {
        int32_t at = 0;
        std::memcpy(&at, start + 60, sizeof at);
        if (at > 0 && SetFilePointer(file, at, nullptr, FILE_BEGIN) != INVALID_SET_FILE_POINTER &&
            ReadFile(file, head, sizeof head, &count, nullptr) && count == sizeof head &&
            std::memcmp(head, "PE\0\0", 4) == 0) {
            result = (head[4] | head[5] << 8) == IMAGE_FILE_MACHINE_I386;
        }
    }
    CloseHandle(file);
    return result;
}

std::wstring serverOf(const std::wstring& classes, const std::wstring& id) {
    return classes + L"\\" + id + L"\\InprocServer32";
}

}  // namespace

RegistryPlaces RegistryPlaces::ofWindows() {
    RegistryPlaces places;
    places.drivers = {{HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO", KEY_WOW64_64KEY},
                      {HKEY_CURRENT_USER, L"SOFTWARE\\ASIO", KEY_WOW64_64KEY}};
    places.drivers32 = {{HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO", KEY_WOW64_32KEY}};
    places.classes = {HKEY_CLASSES_ROOT, L"CLSID", KEY_WOW64_64KEY};
    places.classes32 = {HKEY_CLASSES_ROOT, L"CLSID", KEY_WOW64_32KEY};
    return places;
}

RegistryDrivers::RegistryDrivers(RegistryPlaces places) : places_(std::move(places)) {}

// Why the class of a driver cannot be loaded into this program, or empty.
std::string RegistryDrivers::whyNot(const std::wstring& id) const {
    std::wstring path;
    Key server;
    if (!server.open(places_.classes.root, serverOf(places_.classes.path, id), places_.classes.view) ||
        server.text(nullptr, path) == Key::Text::Missing) {
        Key other;
        if (other.open(places_.classes32.root, serverOf(places_.classes32.path, id), places_.classes32.view)) {
            return "it exists only for 32-bit programs";
        }
        return "its class has no in-process server";
    }
    std::erase(path, L'"');
    // One that Windows finds by its name alone, or in a network, is not looked at.
    const bool onDrive = path.size() > 3 && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/');
    if (!onDrive) return {};
    const std::string file = narrow(path.substr(path.find_last_of(L"\\/") + 1));
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        return "its file " + shown(file) + " is not there";
    }
    if (isFor32Bit(path)) return "its file " + shown(file) + " is for 32-bit programs";
    return {};
}

std::vector<RegistryDrivers::Entry> RegistryDrivers::read(std::vector<std::string>& leftOut) const {
    std::vector<Entry> entries;
    std::vector<std::wstring> keys;  // all that were there, for the comparison with the 32-bit list

    for (const RegistryPlace& place : places_.drivers) {
        Key drivers;
        if (!drivers.open(place.root, place.path, place.view)) continue;
        for (const std::wstring& keyName : drivers.names()) {
            keys.push_back(keyName);
            const auto leave = [&](const std::string& name, const std::string& why) {
                leftOut.push_back(shown(name) + ": " + why);
            };
            Key driver;
            if (!driver.open(drivers.get(), keyName, place.view)) {
                leave(narrow(keyName), "its key cannot be read");
                continue;
            }

            // The name people know is the description; the name of the key is for lack of it.
            Entry entry;
            std::wstring name;
            const Key::Text named = driver.text(L"Description", name);
            if (named == Key::Text::TooLong || name.size() > kLongestName) {
                leave(narrow(keyName), "its name is too long");
                continue;
            }
            entry.name = narrow(name.empty() ? keyName : name);

            std::wstring id;
            if (driver.text(L"CLSID", id) == Key::Text::Missing) {
                leave(entry.name, "it names no CLSID");
                continue;
            }
            if (FAILED(IIDFromString(id.c_str(), &entry.id))) {
                leave(entry.name, "its CLSID is none");
                continue;
            }
            const std::string why = whyNot(id);
            if (!why.empty()) {
                leave(entry.name, why);
                continue;
            }
            const auto same = std::find_if(entries.begin(), entries.end(),
                                           [&](const Entry& known) { return known.name == entry.name; });
            if (same != entries.end()) {
                // The same driver for the computer and for the user is no news.
                if (!IsEqualGUID(same->id, entry.id)) leave(entry.name, "another driver has the same name");
                continue;
            }
            entries.push_back(std::move(entry));
        }
    }

    for (const RegistryPlace& place : places_.drivers32) {
        Key drivers;
        if (!drivers.open(place.root, place.path, place.view)) continue;
        for (const std::wstring& keyName : drivers.names()) {
            if (std::find(keys.begin(), keys.end(), keyName) == keys.end()) {
                leftOut.push_back(shown(narrow(keyName)) + ": it exists only for 32-bit programs");
            }
        }
    }
    return entries;
}

DriverList RegistryDrivers::list() {
    DriverList result;
    for (Entry& entry : read(result.leftOut)) result.names.push_back(std::move(entry.name));
    return result;
}

HRESULT RegistryDrivers::create(const std::string& name, IASIO** driver) {
    *driver = nullptr;
    std::vector<std::string> leftOut;
    for (const Entry& entry : read(leftOut)) {
        if (entry.name != name) continue;
        // ASIO drivers have no interface id of their own: the class id stands for both.
        return CoCreateInstance(entry.id, nullptr, CLSCTX_INPROC_SERVER, entry.id,
                                reinterpret_cast<void**>(driver));
    }
    return REGDB_E_CLASSNOTREG;
}

}  // namespace core
