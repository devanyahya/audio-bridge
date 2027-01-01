// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// From what players send ahead to the output buffers of the driver.
//
// The server's thread puts the sound in, the driver's callback takes it out, and neither
// waits for the other. Every frame has a mark with its number, set when its samples are
// there. The callback looks only at marks with the numbers it wants, so what was played
// once is never found again, and what comes too late lies there unheard. All memory the
// callback needs is taken before.

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "core/asio_sdk.h"

namespace core {

// What one player sends, from one `play` to the next. Made and kept by Outputs.
class Voice {
private:
    friend class Outputs;

    Voice(uint64_t player, std::vector<uint32_t> channels, size_t room);

    const uint64_t player_;
    const std::vector<uint32_t> channels_;    // the outputs, in the order of the samples
    const size_t room_;                       // in frames; number n stands at n % room_
    std::unique_ptr<float[]> samples_;        // channel by channel
    std::vector<std::atomic<uint64_t>> marks_;  // the number of the frame that stands there, plus one
    std::atomic<bool> leaves_{false};         // what is left of it goes down and is not played

    uint32_t level_ = 0;  // only of the callback: how far it has come up, 0 to Outputs::full_
};

class Outputs {
public:
    struct Channel {
        void* halves[2] = {nullptr, nullptr};
        ASIOSampleType type = 0;  // one that fromFloat() writes
    };

    // Before the driver starts: both halves of every channel are silent afterwards.
    Outputs(std::vector<Channel> channels, uint32_t frames, double rate);
    Outputs(const Outputs&) = delete;
    Outputs& operator=(const Outputs&) = delete;

    // --- Of the server's thread.

    // Null when there are too many of them, or too large ones. Without enough memory it throws
    // std::bad_alloc.
    Voice* add(uint64_t player, const std::vector<uint32_t>& channels);
    // Puts frames in that lie one after the other as in the format. The return value says how
    // many came too late. What lies more than a second ahead is passed over.
    uint64_t put(Voice& voice, uint64_t first, const uint8_t* samples, size_t frames) noexcept;
    // It goes down in the next buffer. The pointer is not good any more.
    void letGo(Voice* voice) noexcept;
    // Frees those the callback is done with.
    void clean() noexcept;
    // So many voices this player has here, those that are going down included.
    size_t count(uint64_t player) const noexcept;

    // --- Of the driver's callback.

    // Fills one half completely. `first` is the number of its first frame.
    void fill(size_t half, uint64_t first) noexcept;
    void silence(size_t half) noexcept;

    // --- Of any thread.

    // So many buffers in a row had nothing in them, up to 1000.
    uint32_t quiet() const noexcept { return quiet_.load(); }

private:
    static constexpr size_t kVoices = 64;
    static constexpr size_t kMostBytes = size_t{1024} * 1024 * 1024;  // of all together

    bool mix(Voice& voice, uint64_t first) noexcept;
    void bringDown(size_t begin, size_t end) noexcept;

    const std::vector<Channel> channels_;
    const size_t frames_;
    const uint64_t ahead_;  // one second in frames
    const uint32_t full_;   // 2 ms in frames, and one more: the steps to come up or go down

    std::array<std::unique_ptr<Voice>, kVoices> voices_;
    // Those the callback plays. It takes one out when nothing is left of it.
    std::array<std::atomic<Voice*>, kVoices> playing_{};
    std::atomic<uint64_t> next_{0};  // the first number that can still be reached
    std::atomic<uint32_t> quiet_{1000};

    // Only of the callback.
    std::vector<float> sums_;    // one buffer of every channel, channel by channel
    std::vector<uint8_t> used_;  // whether there is anything in it
    std::vector<float> gains_;   // of one voice, frame by frame
};

}  // namespace core
