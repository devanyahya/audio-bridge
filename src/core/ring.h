// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// Buffers from the driver's callback to the sender, without a lock: one thread writes,
// one thread reads. All memory is taken when it is made. When it is full the writer
// is told so at once and goes on.

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace core {

struct BlockHead {
    uint64_t index = 0;     // counts every call of the driver, also those that found no room
    int64_t time = 0;       // when the driver called
    uint64_t position = 0;  // the driver's own sample position
    bool hasPosition = false;
    bool warned = false;    // an overload or a loss of sync was reported since the last block
};

class BlockRing {
public:
    struct Slot {
        BlockHead* head = nullptr;
        uint8_t* bytes = nullptr;
    };

    BlockRing(size_t slots, size_t blockBytes)
        : blockBytes_(blockBytes), heads_(slots), bytes_(slots * blockBytes) {}

    BlockRing(const BlockRing&) = delete;
    BlockRing& operator=(const BlockRing&) = delete;

    size_t slots() const noexcept { return heads_.size(); }

    // The writer: a free slot, then written() when it is filled. False when the ring is full.
    bool toWrite(Slot& slot) noexcept {
        const uint64_t at = written_.load(std::memory_order_relaxed);
        if (at - read_.load(std::memory_order_acquire) >= heads_.size()) return false;
        slot = slotAt(at);
        return true;
    }
    void written() noexcept {
        written_.store(written_.load(std::memory_order_relaxed) + 1, std::memory_order_release);
    }

    // The reader: the oldest block, then readDone() when it is no longer needed.
    bool toRead(Slot& slot) noexcept {
        const uint64_t at = read_.load(std::memory_order_relaxed);
        if (at == written_.load(std::memory_order_acquire)) return false;
        slot = slotAt(at);
        return true;
    }
    void readDone() noexcept {
        read_.store(read_.load(std::memory_order_relaxed) + 1, std::memory_order_release);
    }

private:
    Slot slotAt(uint64_t at) noexcept {
        const size_t index = static_cast<size_t>(at % heads_.size());
        return Slot{heads_.data() + index, bytes_.data() + index * blockBytes_};
    }

    size_t blockBytes_;
    std::vector<BlockHead> heads_;
    std::vector<uint8_t> bytes_;
    std::atomic<uint64_t> written_{0};
    std::atomic<uint64_t> read_{0};
};

}  // namespace core
