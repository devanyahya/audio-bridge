// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// What waits to be sent to one reader. Text always stays. Sound stays for half a second:
// then the oldest goes, and a `lost` takes its place in the row. Of the positions for a
// player only the newest stays. It goes before the sound, but never before a text that was
// there first.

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

    void position(std::vector<uint8_t> message);

    // Takes the bytes of the next write: several small messages at once, or one large one.
    // False when nothing waits. written() says when that write has ended. The position stays
    // here when it is not wanted yet.
    bool take(std::vector<uint8_t>& bytes, bool withPosition = true);
    bool tookPosition() const { return tookPosition_; }
    void written() { flying_ = 0; }

    bool empty() const { return items_.empty() && position_.empty(); }
    size_t textBytes() const { return textBytes_; }
    // Frames this reader was too slow for, all together.
    uint64_t dropped() const { return dropped_; }

private:
    enum class Kind { Text, Sound, LostByCard, LostByReader };
    struct Item {
        Kind kind;
        std::vector<uint8_t> bytes;  // none for the two losses
        uint64_t frames;
        uint64_t number = 0;  // of a text, counted from 1
    };

    void dropOldestSound();
    void joinLosses(size_t at);

    std::deque<Item> items_;
    size_t sounds_ = 0;      // messages of sound that wait
    uint64_t waiting_ = 0;   // their frames
    uint64_t flying_ = 0;    // frames in the write that runs
    size_t textBytes_ = 0;
    uint64_t dropped_ = 0;

    std::vector<uint8_t> position_;
    uint64_t positionAfter_ = 0;  // the number of the text it must wait for
    uint64_t texts_ = 0;          // so many came in
    uint64_t textsTaken_ = 0;     // and went out
    bool tookPosition_ = false;
};

}  // namespace core
