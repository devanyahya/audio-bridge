// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// The messages of FORMAT.md: cutting them out of bytes, reading commands, writing answers.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/drivers.h"

namespace core {

inline constexpr size_t kHeadBytes = 8;        // kind and length
inline constexpr size_t kSoundHeadBytes = 32;  // stream .. time
inline constexpr uint32_t kMostText = 64 * 1024;
inline constexpr uint32_t kMostSound = 16 * 1024 * 1024;
inline constexpr size_t kMostIdBytes = 256;

// Cuts what one reader sends into messages. It keeps at most one TEXT and what came with it.
class MessageCutter {
public:
    enum class Got { Nothing, Text, Broken };

    void clear();
    void add(const uint8_t* bytes, size_t count);

    // The next TEXT. Kinds not known are passed over. Broken is for good: what comes
    // makes no sense or is announced too long.
    Got next(std::string& text);

private:
    std::vector<uint8_t> bytes_;
    size_t at_ = 0;
    uint64_t skip_ = 0;
    bool broken_ = false;
};

struct Command {
    enum class Do { Bad, List, Open, Listen, Panel, Reopen, Close, Status };

    Do what = Do::Bad;
    std::string id;       // as it was written, or empty
    std::string driver;   // Open
    bool all = false;     // Listen without channels
    std::vector<uint32_t> channels;
    std::string problem;  // Bad: what is wrong, for people
};

// False when the text is no JSON object at all: then the connection ends. An object that
// is no command gives Do::Bad, and the reader gets an answer.
bool parseCommand(std::string_view text, Command& command);

// What the program says. `id` is empty or JSON as it came.
std::string sayHello(std::string_view program, std::string_view version);
std::string sayList(std::string_view id, const std::vector<std::string>& drivers);
std::string sayOpened(std::string_view id, const DriverInfo& info, uint32_t stream);
std::string sayClosed(std::string_view id, std::string_view driver, std::string_view why);
std::string sayListening(std::string_view id, uint32_t set, const std::vector<uint32_t>& channels);
std::string sayPanel(std::string_view id);
std::string sayLeft(std::string_view id);
std::string sayLost(std::string_view where, uint64_t frames);
std::string sayError(std::string_view id, std::string_view code, std::string_view text,
                     std::string_view otherDriver = {});

// The bytes of a TEXT message.
std::vector<uint8_t> textMessage(std::string_view json);

struct SoundHead {
    uint32_t stream = 0;
    uint32_t frames = 0;
    uint32_t channels = 0;
    uint32_t set = 0;
    uint64_t first = 0;
    int64_t time = 0;
};

// The bytes of a SND1 message with silence in it. The samples begin at kHeadBytes + kSoundHeadBytes.
std::vector<uint8_t> soundMessage(const SoundHead& head);

}  // namespace core
