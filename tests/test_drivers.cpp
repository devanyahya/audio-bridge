// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// The list of drivers, over a tree of keys of its own under HKEY_CURRENT_USER that is
// removed again. SOFTWARE\ASIO is not touched.

#include <algorithm>
#include <string>
#include <vector>

#include "bench.h"
#include "check.h"
#include "core/drivers.h"

namespace {

constexpr wchar_t kGood[] = L"%SystemRoot%\\System32\\version.dll";     // 64 bit
constexpr wchar_t kFor32[] = L"%SystemRoot%\\SysWOW64\\version.dll";    // 32 bit

class TestKeys {
public:
    TestKeys() : root_(L"Software\\core-tests-" + std::to_wstring(GetCurrentProcessId())) {
        RegDeleteTreeW(HKEY_CURRENT_USER, root_.c_str());
        // The keys are there also when nothing is in them.
        for (const wchar_t* part : {L"\\list", L"\\list2", L"\\list32", L"\\classes", L"\\classes32"}) {
            HKEY key = nullptr;
            RegCreateKeyExW(HKEY_CURRENT_USER, (root_ + part).c_str(), 0, nullptr, 0, KEY_READ, nullptr, &key, nullptr);
            if (key) RegCloseKey(key);
        }
    }
    ~TestKeys() {
        RegDeleteTreeW(HKEY_CURRENT_USER, root_.c_str());
        RegDeleteKeyW(HKEY_CURRENT_USER, root_.c_str());
    }
    TestKeys(const TestKeys&) = delete;
    TestKeys& operator=(const TestKeys&) = delete;

    void text(const std::wstring& key, const wchar_t* name, const std::wstring& value, DWORD type = REG_SZ) const {
        const LSTATUS result =
            RegSetKeyValueW(HKEY_CURRENT_USER, (root_ + L"\\" + key).c_str(), name, type, value.c_str(),
                            static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
        CHECK(result == ERROR_SUCCESS);
    }
    void number(const std::wstring& key, const wchar_t* name, DWORD value) const {
        RegSetKeyValueW(HKEY_CURRENT_USER, (root_ + L"\\" + key).c_str(), name, REG_DWORD, &value, sizeof value);
    }
    void dll(const std::wstring& id, const std::wstring& path, const wchar_t* classes = L"classes") const {
        text(std::wstring(classes) + L"\\" + id + L"\\InprocServer32", nullptr, path, REG_EXPAND_SZ);
    }
    // One that is all right.
    void driver(const std::wstring& key, const std::wstring& id, const wchar_t* list = L"list") const {
        text(std::wstring(list) + L"\\" + key, L"CLSID", id);
        dll(id, kGood);
    }

    core::RegistryDrivers drivers() const {
        core::RegistryPlaces places;
        const auto place = [&](const wchar_t* part) {
            return core::RegistryPlace{HKEY_CURRENT_USER, root_ + part, KEY_WOW64_64KEY};
        };
        places.drivers = {place(L"\\list"), place(L"\\list2")};
        places.drivers32 = {place(L"\\list32")};
        places.classes = place(L"\\classes");
        places.classes32 = place(L"\\classes32");
        return core::RegistryDrivers(places);
    }

private:
    const std::wstring root_;
};

std::wstring id(int number) {
    wchar_t text[64] = {};
    swprintf(text, 64, L"{%08X-1111-2222-3333-444444444444}", static_cast<unsigned>(number));
    return text;
}

bool leftOut(const core::DriverList& list, const std::string& name, const std::string& why) {
    const bool found = std::any_of(list.leftOut.begin(), list.leftOut.end(), [&](const std::string& line) {
        return line.find(name) != std::string::npos && line.find(why) != std::string::npos;
    });
    if (!found) {
        for (const std::string& line : list.leftOut) std::printf("    left out: %s\n", line.c_str());
    }
    return found;
}

using Names = std::vector<std::string>;

}  // namespace

TEST(drivers_good_ones) {
    const TestKeys keys;
    keys.driver(L"First", id(1));
    keys.driver(L"Second", id(2));
    keys.text(L"list\\Second", L"Description", L"The second \x30AA");
    keys.driver(L"Third", id(3), L"list2");
    keys.dll(id(4), L"\"%SystemRoot%\\System32\\version.dll\"");  // in quotation marks
    keys.text(L"list\\Fourth", L"CLSID", id(4));
    keys.dll(id(5), L"version.dll");  // found by its name alone
    keys.text(L"list\\Fifth", L"CLSID", id(5));
    const core::DriverList list = keys.drivers().list();
    Names names = list.names;
    std::sort(names.begin(), names.end());
    CHECK(names == Names({"Fifth", "First", "Fourth", "The second \xE3\x82\xAA", "Third"}));
    CHECK(list.leftOut.empty());
}

TEST(drivers_no_keys_at_all) {
    core::RegistryPlaces places;
    places.drivers = {{HKEY_CURRENT_USER, L"Software\\core-tests-nothing-here", KEY_WOW64_64KEY}};
    places.classes = places.classes32 = places.drivers[0];
    const core::DriverList list = core::RegistryDrivers(places).list();
    CHECK(list.names.empty() && list.leftOut.empty());
}

TEST(drivers_broken_entries_hurt_nobody) {
    const TestKeys keys;
    keys.driver(L"A good one", id(1));

    keys.text(L"list\\No class", L"Description", L"No class");
    keys.number(L"list\\Number", L"CLSID", 5);
    keys.text(L"list\\Empty", L"CLSID", L"");
    keys.text(L"list\\Words", L"CLSID", L"not a class");
    keys.text(L"list\\Short", L"CLSID", L"{1234}");
    keys.text(L"list\\Path", L"CLSID", id(9) + L"\\..\\..");
    keys.text(L"list\\No server", L"CLSID", id(10));
    keys.text(std::wstring(L"classes\\") + id(11) + L"\\LocalServer32", nullptr, L"x.exe");
    keys.text(L"list\\Other server", L"CLSID", id(11));
    keys.text(L"list\\No file", L"CLSID", id(12));
    keys.dll(id(12), L"C:\\nowhere at all\\gone.dll");
    keys.text(L"list\\Folder", L"CLSID", id(13));
    keys.dll(id(13), L"%SystemRoot%\\System32");
    keys.text(L"list\\Long class", L"CLSID", std::wstring(5000, L'{'));

    keys.driver(L"Z good one", id(2));

    const core::DriverList list = keys.drivers().list();
    CHECK(list.names == Names({"A good one", "Z good one"}));
    CHECK(list.leftOut.size() == 11);
    CHECK(leftOut(list, "\"No class\"", "names no CLSID"));
    CHECK(leftOut(list, "\"Number\"", "names no CLSID"));
    CHECK(leftOut(list, "\"Empty\"", "names no CLSID"));
    CHECK(leftOut(list, "\"Words\"", "its CLSID is none"));
    CHECK(leftOut(list, "\"Short\"", "its CLSID is none"));
    CHECK(leftOut(list, "\"Path\"", "its CLSID is none"));
    CHECK(leftOut(list, "\"No server\"", "no in-process server"));
    CHECK(leftOut(list, "\"Other server\"", "no in-process server"));
    CHECK(leftOut(list, "\"No file\"", "\"gone.dll\" is not there"));
    CHECK(leftOut(list, "\"Folder\"", "is not there"));
    CHECK(leftOut(list, "\"Long class\"", "its CLSID is none"));
}

TEST(drivers_only_for_32_bit) {
    const TestKeys keys;
    keys.driver(L"Both", id(1));
    keys.text(L"list32\\Both", L"CLSID", id(1));
    keys.text(L"list32\\Old one", L"CLSID", id(2));
    // In the list for 64 bit, but its class is only in the other half of the registry.
    keys.text(L"list\\Half", L"CLSID", id(3));
    keys.dll(id(3), kGood, L"classes32");
    // All in its place, but the file is for 32 bit.
    keys.text(L"list\\Wrong file", L"CLSID", id(4));
    keys.dll(id(4), kFor32);
    const core::DriverList list = keys.drivers().list();
    CHECK(list.names == Names({"Both"}));
    CHECK(list.leftOut.size() == 3);
    CHECK(leftOut(list, "\"Old one\"", "only for 32-bit programs"));
    CHECK(leftOut(list, "\"Half\"", "only for 32-bit programs"));
    CHECK(leftOut(list, "\"Wrong file\"", "for 32-bit programs"));
}

TEST(drivers_long_names) {
    const TestKeys keys;
    const std::wstring longest(255, L'k');  // the longest name a key can have
    keys.driver(longest, id(1));
    keys.driver(L"Described", id(2));
    keys.text(L"list\\Described", L"Description", std::wstring(256, L'd'));
    keys.driver(L"Much more", id(3));
    keys.text(L"list\\Much more", L"Description", std::wstring(30'000, L'd'));
    keys.driver(L"Just right", id(4));
    keys.text(L"list\\Just right", L"Description", std::wstring(255, L'r'));
    const core::DriverList list = keys.drivers().list();
    Names names = list.names;
    std::sort(names.begin(), names.end());
    CHECK(names == Names({std::string(255, 'k'), std::string(255, 'r')}));
    CHECK(list.leftOut.size() == 2);
    CHECK(leftOut(list, "\"Described\"", "too long"));
    CHECK(leftOut(list, "\"Much more\"", "too long"));
}

TEST(drivers_same_name_twice) {
    const TestKeys keys;
    keys.driver(L"Key 1", id(1));
    keys.text(L"list\\Key 1", L"Description", L"Card");
    keys.driver(L"Key 2", id(2));
    keys.text(L"list\\Key 2", L"Description", L"Card");
    // The very same driver for the computer and for the user.
    keys.driver(L"Key 1", id(1), L"list2");
    keys.text(L"list2\\Key 1", L"Description", L"Card");
    const core::DriverList list = keys.drivers().list();
    CHECK(list.names == Names({"Card"}));
    CHECK(list.leftOut.size() == 1);
    CHECK(leftOut(list, "\"Card\"", "same name"));
}

TEST(drivers_what_is_not_there_cannot_be_loaded) {
    const TestKeys keys;
    IASIO* driver = nullptr;
    CHECK(keys.drivers().create("Nobody", &driver) == REGDB_E_CLASSNOTREG);
    CHECK(driver == nullptr);
}

TEST(drivers_of_this_computer) {
    // Only that it comes back with something it can stand for, whatever is installed here.
    const core::DriverList list = core::RegistryDrivers().list();
    for (const std::string& name : list.names) {
        CHECK(!name.empty() && std::count(list.names.begin(), list.names.end(), name) == 1);
    }
}
