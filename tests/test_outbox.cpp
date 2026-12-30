// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "check.h"
#include "core/message.h"
#include "core/outbox.h"
#include "core/ring.h"

using core::Outbox;

namespace {

std::vector<uint8_t> sound(uint64_t first, uint32_t frames) {
    core::SoundHead head;
    head.first = first;
    head.frames = frames;
    head.channels = 1;
    return core::soundMessage(head);
}

// All that waits, as words: "T:..." for a text, "S:first" for sound.
std::vector<std::string> all(Outbox& box) {
    std::vector<std::string> words;
    std::vector<uint8_t> bytes;
    while (box.take(bytes)) {
        size_t at = 0;
        while (at < bytes.size()) {
            uint32_t length = 0;
            std::memcpy(&length, bytes.data() + at + 4, 4);
            if (bytes[at] == 'T') {
                words.push_back("T:" + std::string(bytes.begin() + static_cast<std::ptrdiff_t>(at) + 8,
                                                   bytes.begin() + static_cast<std::ptrdiff_t>(at) + 8 + length));
            } else {
                uint64_t first = 0;
                std::memcpy(&first, bytes.data() + at + 8 + 16, 8);
                words.push_back("S:" + std::to_string(first));
            }
            at += 8 + length;
        }
    }
    return words;
}

std::string lost(const char* where, uint64_t frames) { return "T:" + core::sayLost(where, frames); }

}  // namespace

TEST(outbox_keeps_the_order) {
    Outbox box;
    box.text("1");
    box.sound(sound(0, 100), 100, 1000);
    box.text("2");
    box.lostByCard(7);
    box.sound(sound(107, 100), 100, 1000);
    CHECK(!box.empty());
    CHECK(all(box) == std::vector<std::string>({"T:1", "S:0", "T:2", lost("card", 7), "S:107"}));
    CHECK(box.empty() && box.textBytes() == 0 && box.dropped() == 0);
}

TEST(outbox_drops_the_oldest_sound_only) {
    Outbox box;
    box.text("hello");
    for (uint64_t i = 0; i < 10; ++i) box.sound(sound(i * 100, 100), 100, 300);
    box.text("bye");
    CHECK(all(box) ==
          std::vector<std::string>({"T:hello", lost("reader", 700), "S:700", "S:800", "S:900", "T:bye"}));
    CHECK(box.dropped() == 700);
}

TEST(outbox_losses_stay_where_they_were) {
    Outbox box;
    for (uint64_t i = 0; i < 3; ++i) box.sound(sound(i * 100, 100), 100, 300);
    box.text("reopened");
    for (uint64_t i = 0; i < 5; ++i) box.sound(sound(i * 100, 100), 100, 300);
    CHECK(all(box) == std::vector<std::string>({lost("reader", 300), "T:reopened", lost("reader", 200), "S:200",
                                                "S:300", "S:400"}));
}

TEST(outbox_stays_small_when_nobody_reads) {
    Outbox box;
    for (uint64_t i = 0; i < 100'000; ++i) {
        if (i % 3 == 0) box.lostByCard(10);
        box.sound(sound(i * 100, 100), 100, 1000);
    }
    const std::vector<std::string> words = all(box);
    CHECK(words.size() <= 2 + 10 + 4);
    REQUIRE(words.size() > 2);
    CHECK(words[0].find("\"card\"") != std::string::npos);
    CHECK(words[1] == lost("reader", 100'000ull * 100 - 1000));
}

TEST(outbox_one_block_longer_than_the_limit_stays) {
    Outbox box;
    box.sound(sound(0, 5000), 5000, 1000);
    box.sound(sound(5000, 5000), 5000, 1000);
    CHECK(all(box) == std::vector<std::string>({lost("reader", 5000), "S:5000"}));
}

TEST(outbox_what_is_on_the_way_counts) {
    Outbox box;
    std::vector<uint8_t> bytes;
    box.sound(sound(0, 800), 800, 1000);
    CHECK(box.take(bytes));
    box.sound(sound(800, 200), 200, 1000);
    CHECK(box.dropped() == 0);
    box.sound(sound(1000, 200), 200, 1000);
    CHECK(box.dropped() == 200);
}

TEST(ring_between_two_threads) {
    core::BlockRing ring(16, 8);
    constexpr uint64_t kCount = 200'000;
    std::thread writer([&] {
        for (uint64_t i = 0; i < kCount;) {
            core::BlockRing::Slot slot;
            if (!ring.toWrite(slot)) {
                std::this_thread::yield();
                continue;
            }
            slot.head->index = i;
            std::memcpy(slot.bytes, &i, 8);
            ring.written();
            ++i;
        }
    });
    uint64_t next = 0;
    bool good = true;
    while (next < kCount) {
        core::BlockRing::Slot slot;
        if (!ring.toRead(slot)) {
            std::this_thread::yield();
            continue;
        }
        uint64_t value = 0;
        std::memcpy(&value, slot.bytes, 8);
        good = good && slot.head->index == next && value == next;
        ++next;
        ring.readDone();
    }
    writer.join();
    CHECK(good);
    core::BlockRing::Slot slot;
    CHECK(!ring.toRead(slot));
    for (int i = 0; i < 16; ++i) {
        CHECK(ring.toWrite(slot));
        ring.written();
    }
    CHECK(!ring.toWrite(slot));
}
