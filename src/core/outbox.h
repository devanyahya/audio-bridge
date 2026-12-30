// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// What waits to be sent to one reader. Text always stays. Sound stays for half a second:
// then the oldest goes, and a `lost` takes its place in the row.

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string_view>
#include <vector>

namespace core {

class Outbox {
public:
    void clear();

    void text(std::string_view json);
    void lostByCard(uint64_t frames);

    // `message` holds `frames` frames of sound. At most `most` frames wait, those on the way
    // to the reader included, but the newest message always stays.
    void sound(std::vector<uint8_t> message, uint32_t frames, uint64_t most);

    // Takes the bytes of the next write: several small messages at once, or one large one.
    // False when nothing waits. written() says when that write has ended.
    bool take(std::vector<uint8_t>& bytes);
    void written() { flying_ = 0; }

    bool empty() const { return items_.empty(); }
    size_t textBytes() const { return textBytes_; }
    // Frames this reader was too slow for, all together.
    uint64_t dropped() const { return dropped_; }

private:
    enum class Kind { Text, Sound, LostByCard, LostByReader };
    struct Item {
        Kind kind;
        std::vector<uint8_t> bytes;  // none for the two losses
        uint64_t frames;
    };

    void dropOldestSound();
    void joinLosses(size_t at);

    std::deque<Item> items_;
    size_t sounds_ = 0;      // messages of sound that wait
    uint64_t waiting_ = 0;   // their frames
    uint64_t flying_ = 0;    // frames in the write that runs
    size_t textBytes_ = 0;
    uint64_t dropped_ = 0;
};

}  // namespace core
