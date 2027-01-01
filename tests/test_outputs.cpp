// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// The way from what players send to the driver's buffers, without a driver and a pipe.

#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <vector>

#include "check.h"
#include "core/outputs.h"

using core::Outputs;
using core::Voice;

namespace {

// So many frames come up or go down at 48 kHz.
constexpr size_t kFade = 96;

// Output buffers in the place of a driver, and what was heard from them.
struct Card {
    explicit Card(size_t channels, uint32_t size, double rate = 48000)
        : frames(size), memory(channels * 2, std::vector<float>(size, 0.77f)) {
        std::vector<Outputs::Channel> all;
        for (size_t c = 0; c < channels; ++c) {
            all.push_back({{memory[c * 2].data(), memory[c * 2 + 1].data()}, ASIOSTFloat32LSB});
        }
        outputs = std::make_unique<Outputs>(std::move(all), size, rate);
        heard.resize(channels);
    }

    // One call of the driver.
    void call(int count = 1) {
        for (int n = 0; n < count; ++n) {
            for (size_t c = 0; c < heard.size(); ++c) {
                std::vector<float>& buffer = memory[c * 2 + half];
                std::fill(buffer.begin(), buffer.end(), 0.77f);
            }
            outputs->fill(half, next);
            for (size_t c = 0; c < heard.size(); ++c) {
                const std::vector<float>& buffer = memory[c * 2 + half];
                heard[c].insert(heard[c].end(), buffer.begin(), buffer.end());
            }
            half ^= 1;
            next += frames;
        }
    }
    uint64_t put(Voice* voice, uint64_t first, const std::vector<float>& samples, size_t channels = 1) {
        return outputs->put(*voice, first, reinterpret_cast<const uint8_t*>(samples.data()), samples.size() / channels);
    }

    size_t frames;
    std::vector<std::vector<float>> memory;
    std::unique_ptr<Outputs> outputs;
    std::vector<std::vector<float>> heard;
    size_t half = 0;
    uint64_t next = 0;
};

bool silent(const std::vector<float>& heard, size_t from, size_t to) {
    for (size_t i = from; i < to; ++i) {
        if (heard[i] != 0.0f) {
            std::printf("    frame %zu is %g\n", i, static_cast<double>(heard[i]));
            return false;
        }
    }
    return true;
}
bool all(const std::vector<float>& heard, size_t from, size_t to, float value) {
    for (size_t i = from; i < to; ++i) {
        if (heard[i] != value) {
            std::printf("    frame %zu is %g\n", i, static_cast<double>(heard[i]));
            return false;
        }
    }
    return true;
}
// Comes up from frame `from` on, in even steps and without a jump.
bool comesUp(const std::vector<float>& heard, size_t from, float value) {
    bool good = true;
    for (size_t i = 0; i < kFade; ++i) {
        const float wanted = value * static_cast<float>(i + 1) / static_cast<float>(kFade + 1);
        good = good && std::fabs(heard[from + i] - wanted) < 1e-6f;
    }
    return good;
}
bool goesDown(const std::vector<float>& heard, size_t to, float value, size_t frames = kFade) {
    bool good = true;
    for (size_t i = 0; i < frames; ++i) {
        const float wanted = value * static_cast<float>(i + 1) / static_cast<float>(frames + 1);
        good = good && std::fabs(heard[to - 1 - i] - wanted) < 1e-6f;
    }
    return good;
}

}  // namespace

TEST(outputs_are_silent_from_the_start) {
    Card card(3, 64);
    for (const std::vector<float>& buffer : card.memory) CHECK(silent(buffer, 0, 64));
    card.call(3);
    for (const std::vector<float>& heard : card.heard) CHECK(silent(heard, 0, heard.size()));
    CHECK(card.outputs->quiet() >= 3);
}

TEST(outputs_every_sample_at_its_number) {
    for (const uint32_t frames : {16u, 64u, 100u, 256u, 8192u}) {
        Card card(4, frames);
        card.call(2);
        Voice* voice = card.outputs->add(1, {2, 0});
        REQUIRE(voice);
        // Pieces of changing length, for longer than the ring is.
        const uint64_t first = card.next + 7;
        uint64_t sent = first;
        size_t size = 1;
        const auto sample = [](uint64_t number, size_t channel) {
            return static_cast<float>((number * 2 + channel) % 16'000'000) / 16'777'216.0f - 0.25f;
        };
        while (card.next < 120'000) {
            while (sent < card.next + 3 * frames + 500) {
                std::vector<float> samples;
                for (size_t i = 0; i < size; ++i) {
                    samples.push_back(sample(sent + i, 0));
                    samples.push_back(sample(sent + i, 1));
                }
                CHECK(card.put(voice, sent, samples, 2) == 0);
                sent += size;
                size = size * 5 % 1009 + 1;
            }
            card.call();
        }
        bool same = true;
        for (size_t i = static_cast<size_t>(first) + kFade; i < card.heard[0].size(); ++i) {
            same = same && card.heard[2][i] == sample(i, 0) && card.heard[0][i] == sample(i, 1);
        }
        CHECK(same);
        CHECK(silent(card.heard[2], 0, static_cast<size_t>(first)));
        CHECK(silent(card.heard[1], 0, card.heard[1].size()) && silent(card.heard[3], 0, card.heard[3].size()));
    }
}

TEST(outputs_come_up_and_go_down) {
    Card card(1, 256);
    Voice* voice = card.outputs->add(1, {0});
    card.put(voice, 300, std::vector<float>(500, 0.5f));  // ends at 800, within the buffer from 768 on
    card.call(4);
    CHECK(silent(card.heard[0], 0, 300) && silent(card.heard[0], 800, 1024));
    CHECK(comesUp(card.heard[0], 300, 0.5f));
    CHECK(all(card.heard[0], 300 + kFade, 768, 0.5f));
    CHECK(goesDown(card.heard[0], 800, 0.5f, 32));  // only this buffer was still there for it

    // Longer than 2 ms within the buffer: no more than these.
    card.put(voice, 1024, std::vector<float>(200, 0.5f));
    card.call();
    CHECK(comesUp(card.heard[0], 1024, 0.5f));
    CHECK(all(card.heard[0], 1024 + kFade, 1224 - kFade, 0.5f));
    CHECK(goesDown(card.heard[0], 1224, 0.5f) && silent(card.heard[0], 1224, 1280));
}

TEST(outputs_hole_late_twice_and_far_ahead) {
    Card card(1, 256);
    Voice* voice = card.outputs->add(1, {0});
    const auto put = [&](uint64_t first, size_t count, float value) {
        return card.put(voice, first, std::vector<float>(count, value));
    };
    CHECK(put(0, 1024, 0.25f) == 0);
    CHECK(put(1100, 1000, 0.25f) == 0);  // a hole from 1024 to 1100
    card.call(2);
    // Too late, and the rest of it in time. What follows stays where it was.
    CHECK(put(0, 100, 0.9f) == 100);
    CHECK(put(400, 200, 0.5f) == 112);
    CHECK(put(512, 88, 0.5f) == 0);
    card.call(6);
    const std::vector<float>& heard = card.heard[0];
    CHECK(all(heard, kFade, 512, 0.25f) && all(heard, 512, 600, 0.5f) && all(heard, 600, 1024, 0.25f));
    CHECK(silent(heard, 1024, 1100) && comesUp(heard, 1100, 0.25f) && all(heard, 1100 + kFade, 2048, 0.25f));

    // Sent twice in time: the later one counts.
    CHECK(put(2048, 600, 0.1f) == 0 && put(2148, 100, 0.3f) == 0);
    card.call(2);
    CHECK(all(heard, 2048, 2148, 0.1f) && all(heard, 2148, 2248, 0.3f) && all(heard, 2248, 2560, 0.1f));

    // One second is the most, to the frame.
    const uint64_t next = card.next;
    CHECK(put(next + 48'000, 2, 0.7f) == 0);
    CHECK(put(next + 48'001, 500, 0.7f) == 0);
    CHECK(put(std::numeric_limits<uint64_t>::max() - 10, 10, 0.7f) == 0);
    CHECK(put(1ull << 63, 10, 0.7f) == 0);
    card.call(400);
    for (size_t i = static_cast<size_t>(next) + 256; i < heard.size(); ++i) {
        if (i == next + 48'000) continue;
        if (heard[i] != 0.0f) {
            CHECK(!"silence");
            break;
        }
    }
    CHECK(heard[static_cast<size_t>(next) + 48'000] > 0);
}

TEST(outputs_what_is_let_go_goes_down) {
    for (const uint32_t frames : {16u, 64u, 256u, 2048u}) {
        Card card(2, frames);
        Voice* voice = card.outputs->add(5, {1});
        card.put(voice, 0, std::vector<float>(40'000, 0.5f));
        while (card.next < 4096) card.call();
        CHECK(card.outputs->count(5) == 1);
        card.outputs->letGo(voice);
        const auto at = static_cast<size_t>(card.next);
        card.call(200);
        CHECK(goesDown(card.heard[1], at + kFade, 0.5f));
        CHECK(all(card.heard[1], at - 100, at, 0.5f));
        CHECK(silent(card.heard[1], at + kFade, card.heard[1].size()));
        card.outputs->clean();
        CHECK(card.outputs->count(5) == 0);
    }
    // While it is still coming up: down from where it is. And with nothing sent ahead: at once.
    Card card(1, 16);
    Voice* voice = card.outputs->add(1, {0});
    card.put(voice, 0, std::vector<float>(1000, 0.97f));
    card.call(2);
    card.outputs->letGo(voice);
    card.call(10);
    CHECK(std::fabs(card.heard[0][31] - 0.32f) < 1e-5f && std::fabs(card.heard[0][32] - 0.31f) < 1e-5f);
    CHECK(card.heard[0][62] > 0 && silent(card.heard[0], 63, card.heard[0].size()));
    voice = card.outputs->add(1, {0});
    card.put(voice, card.next, std::vector<float>(160, 0.97f));
    card.call(10);
    card.outputs->letGo(voice);
    const size_t at = card.heard[0].size();
    CHECK(card.heard[0].back() > 0.9f);
    card.call(10);
    CHECK(silent(card.heard[0], at, card.heard[0].size()));
    CHECK(card.outputs->quiet() >= 10);
}

TEST(outputs_add_up_and_are_cut) {
    Card card(3, 128);
    Voice* one = card.outputs->add(1, {0, 1});
    Voice* two = card.outputs->add(2, {1, 2});
    const float infinite = std::numeric_limits<float>::infinity();
    std::vector<float> a;
    std::vector<float> b;
    for (size_t i = 0; i < 1024; ++i) {
        a.push_back(0.5f);
        b.push_back(0.25f);
        a.push_back(i < 512 ? 0.125f : i < 600 ? 0.9f : i < 700 ? -0.9f : i < 800 ? 5.0f : 3e38f);
        b.push_back(0.0625f);
    }
    for (size_t i = 0; i < 1024; ++i) {
        b[i * 2] = i < 512 ? 0.25f : i < 600 ? 0.9f : i < 700 ? -0.9f : i < 800 ? -4.5f : 3e38f;
        b[i * 2 + 1] = i < 700 ? 0.0625f : i % 3 == 0 ? std::nanf("") : i % 3 == 1 ? infinite : -infinite;
    }
    card.put(one, 0, a, 2);
    card.put(two, 0, b, 2);
    card.call(8);
    CHECK(all(card.heard[0], kFade, 1024, 0.5f));
    CHECK(all(card.heard[1], kFade, 512, 0.375f));
    CHECK(all(card.heard[1], 512, 600, 1.0f) && all(card.heard[1], 600, 700, -1.0f));
    CHECK(all(card.heard[1], 700, 800, 0.5f));  // over full scale on the way, but not in the end
    CHECK(all(card.heard[1], 800, 1024, 1.0f));
    CHECK(all(card.heard[2], kFade, 700, 0.0625f) && silent(card.heard[2], 700, 1024));

    // One goes, the other one stays as it was.
    card.put(one, 1024, std::vector<float>(2 * 1024, 0.5f), 2);
    card.put(two, 1024, std::vector<float>(2 * 1024, 0.25f), 2);
    card.call(2);
    card.outputs->letGo(one);
    card.call(4);
    CHECK(all(card.heard[1], 1024, 1280, 0.75f) && all(card.heard[1], 1280 + kFade, 1792, 0.25f));
    CHECK(silent(card.heard[0], 1280 + kFade, 1792) && all(card.heard[2], 1024 + kFade, 1792, 0.25f));
}

TEST(outputs_the_numbers_may_jump) {
    // The card has lost sound: what was for the lost frames is not heard later.
    Card card(1, 256);
    Voice* voice = card.outputs->add(1, {0});
    std::vector<float> samples(4096);
    for (size_t i = 0; i < samples.size(); ++i) samples[i] = static_cast<float>(i) / 8192.0f;
    card.put(voice, 0, samples);
    card.call(2);
    card.next += 1000;
    card.call(2);
    bool same = true;
    for (size_t i = 0; i < 512; ++i) same = same && card.heard[0][512 + i] == samples[1512 + i];
    CHECK(same);
}

TEST(outputs_have_an_end_of_their_room) {
    Card card(1, 64);
    std::vector<Voice*> voices;
    while (Voice* voice = card.outputs->add(voices.size(), {0})) {
        voices.push_back(voice);
        REQUIRE(voices.size() <= 64);
    }
    CHECK(voices.size() == 64);
    for (Voice* voice : voices) card.put(voice, 0, std::vector<float>(1000, 1.0f / 128));
    card.call(4);
    CHECK(all(card.heard[0], kFade, 256, 0.5f));
    for (Voice* voice : voices) card.outputs->letGo(voice);
    card.call(3);
    CHECK(card.outputs->add(1, {0}) != nullptr);
}
