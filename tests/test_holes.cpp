// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include <cstdint>

#include "check.h"
#include "core/clock.h"
#include "core/holes.h"

using core::HoleFinder;

namespace {

// A card at 48000 Hz with buffers of 256, whose clock runs as it should.
struct Card {
    HoleFinder finder;
    uint64_t frame = 0;   // real frames since the start
    uint64_t offset = 0;  // the driver counts from here
    uint64_t found = 0;

    Card() { finder.start(256, 48000); }

    int64_t time() const { return 1'000'000 + static_cast<int64_t>(frame * 10'000'000 / 48000); }

    uint64_t block(int64_t late = 0, int64_t wrong = 0, bool position = true, bool warned = false) {
        HoleFinder::Block block;
        block.time = time() + late;
        block.hasPosition = position;
        block.position = position ? frame + offset + static_cast<uint64_t>(wrong) : 0;
        block.warned = warned;
        const uint64_t hole = finder.next(block);
        found += hole;
        frame += 256;
        return hole;
    }
    void blocks(int count) {
        for (int i = 0; i < count; ++i) block();
    }
};

}  // namespace

TEST(holes_none_in_good_sound) {
    Card card;
    card.offset = 256;  // some drivers begin with the end of the first buffer
    card.blocks(1000);
    CHECK(card.found == 0);
}

TEST(holes_exact_driver_tells_them_at_once) {
    Card card;
    card.blocks(100);
    card.frame += 480;
    CHECK(card.block() == 480);
    card.blocks(100);
    card.frame += 256;
    CHECK(card.block() == 256);
    card.blocks(10);
    CHECK(card.found == 736);
}

TEST(holes_in_a_row_are_all_found) {
    Card card;
    card.blocks(100);
    for (int i = 0; i < 20; ++i) {
        card.frame += 256;
        card.blocks(3);
    }
    card.blocks(100);
    CHECK(card.found == 20 * 256);
}

TEST(holes_early_one_is_found_later) {
    Card card;
    card.blocks(5);
    card.frame += 1000;
    card.blocks(30);
    CHECK(card.found == 1000);
}

TEST(holes_late_thread_is_none) {
    Card card;
    card.blocks(50);
    for (int i = 0; i < 20; ++i) {
        CHECK(card.block(500'000) == 0);  // 50 ms late, again and again
        card.blocks(5);
    }
    CHECK(card.found == 0);
}

TEST(holes_position_from_a_clock_wavers) {
    // A driver that reads its position from a clock when it calls: late calls are ahead.
    Card card;
    for (int i = 0; i < 2000; ++i) {
        const int64_t late = i % 50 == 0 ? 1500 : i % 7 * 20;
        card.block(late * 10'000'000 / 48000, late);
    }
    CHECK(card.found == 0);
    // A real one is found all the same, to the nearest that such a position allows.
    card.frame += 4800;
    for (int i = 0; i < 40; ++i) card.block(0, i % 7 * 20);
    CHECK(card.found > 4600 && card.found < 5000);
}

TEST(holes_counter_set_anew_is_none) {
    Card card;
    card.blocks(100);
    card.offset = 0 - card.frame;  // back to 0
    card.blocks(100);
    card.offset += 1'000'000'000;  // six hours ahead
    card.blocks(100);
    CHECK(card.found == 0);
}

TEST(holes_counter_of_32_bits_goes_over_its_end) {
    HoleFinder finder;
    finder.start(256, 48000);
    uint64_t position = 0xFFFFFFFFull - 256 * 50 + 1;
    uint64_t found = 0;
    for (int i = 0; i < 200; ++i) {
        HoleFinder::Block block;
        block.time = i * 53'333;
        block.hasPosition = true;
        block.position = position & 0xFFFFFFFF;
        found += finder.next(block);
        position += 256;
    }
    CHECK(found == 0);
}

TEST(holes_nonsense_positions) {
    for (const uint64_t step : {uint64_t{0}, uint64_t{1}, uint64_t{255}, uint64_t{512}, uint64_t{2048}}) {
        HoleFinder finder;
        finder.start(256, 48000);
        uint64_t found = 0;
        for (int i = 0; i < 2000; ++i) {
            HoleFinder::Block block;
            block.time = static_cast<int64_t>(i) * 53'333;
            block.hasPosition = true;
            block.position = step * static_cast<uint64_t>(i);
            found += finder.next(block);
        }
        // The clock does not agree with a position that runs away. At most what the slack lets through.
        CHECK(found <= 3 * 4800);
    }
}

TEST(holes_without_position) {
    Card card;
    for (int i = 0; i < 50; ++i) card.block(0, 0, false);
    // 40 ms late, and the driver says nothing: only late.
    CHECK(card.block(400'000, 0, false) == 0);
    for (int i = 0; i < 10; ++i) card.block(0, 0, false);
    // The driver reports an overload, but nothing is late: nothing to say how much.
    CHECK(card.block(0, 0, false, true) == 0);
    // An overload, and the clock says that four buffers never came.
    card.frame += 4 * 256;
    CHECK(card.block(0, 0, false, true) == 4 * 256);
    CHECK(card.found == 4 * 256);
}

TEST(holes_skipped_blocks_are_not_counted_twice) {
    Card card;
    card.blocks(100);
    card.frame += 3 * 256;  // the driver called three times, but nobody took the sound
    HoleFinder::Block block;
    block.time = card.time();
    block.hasPosition = true;
    block.position = card.frame;
    block.skipped = 3;
    CHECK(card.finder.next(block) == 0);
    card.frame += 256;
    card.blocks(100);
    CHECK(card.found == 0);
}
