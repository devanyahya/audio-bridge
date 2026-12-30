// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// Finds sound that the card has lost, from what the driver says about each buffer.
//
// Most drivers count the samples exactly: from one buffer to the next the position grows
// by just the buffer. When such a driver jumps ahead, the jump is the hole.
// Others only estimate the position from a clock, so a late thread alone moves it. Their
// position counts only when it stays ahead for several buffers and the clock agrees.
// A driver without a position is believed when it reports a drop-out itself; then the
// clock says how much is missing. A buffer that is only late is never a hole.

#pragma once

#include <cstdint>

namespace core {

class HoleFinder {
public:
    struct Block {
        int64_t time = 0;          // when it was handed over, in 100 ns
        bool hasPosition = false;
        uint64_t position = 0;     // the driver's sample position
        bool warned = false;       // the driver reported an overload or a loss of sync
        uint64_t skipped = 0;      // buffers known to be missing between the last block and this one
    };

    void start(uint32_t frames, double rate) noexcept;

    // How many frames are missing before this block, those of `skipped` not counted.
    uint64_t next(const Block& block) noexcept;

private:
    uint64_t byPosition(int64_t ahead, const Block& block) noexcept;
    uint64_t byClock(const Block& block) const noexcept;

    int64_t frames_ = 0;
    double rate_ = 0;
    int64_t longest_ = 0;    // a jump longer than this is a counter that was set anew

    bool any_ = false;       // a block has come
    int64_t firstTime_ = 0;
    int64_t lastTime_ = 0;
    int64_t counted_ = 0;    // frames up to the last block, holes included

    bool hasLast_ = false;
    uint64_t last_ = 0;      // the last position

    int steady_ = 0;         // blocks in a row whose position grew by just the buffer
    bool exact_ = false;     // this driver counts exactly
    bool useless_ = false;   // its position runs away from the clock
    int64_t offset_ = 0;     // how far the position of an inexact driver is ahead
    int64_t least_ = 0;      // the smallest offset in the blocks counted by ahead_
    int ahead_ = 0;          // blocks in a row that were a buffer ahead or more
};

}  // namespace core
