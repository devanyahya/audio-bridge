// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// The drivers installed, and what is known of one that is open.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/asio_sdk.h"

namespace core {

// More inputs than this are not opened: their names would not fit into one message. Of the
// outputs only the first ones are opened, when there are more.
inline constexpr size_t kMostInputs = 512;
inline constexpr size_t kMostOutputs = 512;

// A driver with a longer name is left out. The names of registry keys end here too.
inline constexpr size_t kLongestName = 255;

struct Channel {
    std::string name;
    ASIOSampleType type = 0;
    bool supported = false;  // false: this program does not know its samples, it is silent
};

struct DriverInfo {
    std::string driver;
    double rate = 0;
    uint32_t frames = 0;   // of one buffer
    uint32_t latency = 0;  // of the inputs, in frames
    std::vector<Channel> channels;

    std::vector<Channel> outputs;  // of the card, whether they are open or not
    bool playable = false;         // they are open
    uint32_t outputLatency = 0;    // only when they are
};

struct DriverList {
    std::vector<std::string> names;
    std::vector<std::string> leftOut;  // for the log: which entry is not in the list, and why
};

// Where drivers come from. The program knows only RegistryDrivers.
class DriverSource {
public:
    virtual ~DriverSource() = default;

    // Loads nothing. Called often and from any thread.
    virtual DriverList list() = 0;

    // Loads a driver. Called on the thread that keeps it, inside its COM apartment.
    virtual HRESULT create(const std::string& name, IASIO** driver) = 0;
};

struct RegistryPlace {
    HKEY root = nullptr;
    std::wstring path;
    REGSAM view = 0;  // KEY_WOW64_64KEY or KEY_WOW64_32KEY
};

struct RegistryPlaces {
    std::vector<RegistryPlace> drivers;
    std::vector<RegistryPlace> drivers32;  // for 32-bit programs: only to say why one is missing
    RegistryPlace classes;                 // where CLSIDs are
    RegistryPlace classes32;

    // SOFTWARE\ASIO of the computer, then of the user.
    static RegistryPlaces ofWindows();
};

// The drivers in the registry. The list is whole whatever stands there: an entry that cannot
// be a driver for this program is left out, and the others are not concerned.
class RegistryDrivers final : public DriverSource {
public:
    explicit RegistryDrivers(RegistryPlaces places = RegistryPlaces::ofWindows());

    DriverList list() override;
    HRESULT create(const std::string& name, IASIO** driver) override;

private:
    struct Entry {
        std::string name;
        CLSID id{};
    };
    std::vector<Entry> read(std::vector<std::string>& leftOut) const;
    std::string whyNot(const std::wstring& id) const;

    const RegistryPlaces places_;
};

}  // namespace core
