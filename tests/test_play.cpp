// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// Outputs as players see them, with fake cards that remember what they have played.

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "bench.h"
#include "check.h"
#include "core/clock.h"
#include "core/convert.h"
#include "core/log.h"
#include "core/message.h"
#include "dll_driver.h"
#include "pipe_reader.h"

namespace {

const char* const kOpen = R"({"do":"open","driver":"A"})";
const char* const kOpenToPlay = R"({"do":"open","driver":"A","outputs":true})";
const char* const kPlayBoth = R"({"do":"play","channels":[0,1]})";
const char* const kStatus = R"({"do":"status"})";

// The frames in which sound comes up or goes down.
size_t fade(double rate) { return static_cast<size_t>(rate * 0.002); }

// What the players here play: every sample tells its place in the choice and its number. It
// is never 0 and exact in 24 bit, up to 120 channels stay below full scale.
float played(size_t channel, uint64_t number) {
    return static_cast<float>(channel * 4096 + number % 4096 + 1) / 524288.0f;
}

std::vector<float> piece(size_t channels, uint64_t first, size_t frames) {
    std::vector<float> samples;
    samples.reserve(channels * frames);
    for (size_t i = 0; i < frames; ++i) {
        for (size_t c = 0; c < channels; ++c) samples.push_back(played(c, first + i));
    }
    return samples;
}
std::vector<float> level(size_t channels, size_t frames, float value) {
    return std::vector<float>(channels * frames, value);
}

std::string choice(const char* what, const std::vector<uint32_t>& channels) {
    std::string list;
    for (const uint32_t channel : channels) list += (list.empty() ? "" : ",") + std::to_string(channel);
    return std::string("{\"do\":\"") + what + "\",\"channels\":[" + list + "]}";
}

// Connected, greeted, and with the outputs open.
void openToPlay(PipeReader& player, const Bench& bench) {
    REQUIRE(player.connect(bench.pipe()));
    REQUIRE(player.hears("hello"));
    CHECK(player.text.find("plays") && player.text.find("plays")->boolean);
    REQUIRE(player.asks(kOpenToPlay, "opened"));
    REQUIRE(player.text.find("playable") && player.text.find("playable")->boolean);
}
// And with a choice, so that it can send from player.position.next on.
void startToPlay(PipeReader& player, const Bench& bench, const std::vector<uint32_t>& channels = {0, 1}) {
    openToPlay(player, bench);
    REQUIRE(player.asks(choice("play", channels), "playing"));
    REQUIRE(player.hearsPosition());
}

// All that was sent before is where the callback finds it: the answer comes after it.
bool arrived(PipeReader& player) { return player.asks(R"({"do":"list"})", "list"); }

bool isSilent(const std::vector<float>& heard, size_t from, size_t to) {
    for (size_t i = from; i < std::min(to, heard.size()); ++i) {
        if (heard[i] != 0.0f) {
            std::printf("    frame %zu is %g\n", i, static_cast<double>(heard[i]));
            return false;
        }
    }
    return true;
}
bool isAll(const std::vector<float>& heard, size_t from, size_t to, float value) {
    for (size_t i = from; i < to; ++i) {
        if (i >= heard.size() || heard[i] != value) {
            std::printf("    frame %zu is %g\n", i, i < heard.size() ? static_cast<double>(heard[i]) : -1.0);
            return false;
        }
    }
    return true;
}

// No noise in the first buffers, and nothing written where it does not belong.
bool clean(const Plan& plan) { return plan.noise == 0 && plan.overrun == 0; }

}  // namespace

// --- what is heard ------------------------------------------------------------------

TEST(play_every_sample_type_bit_by_bit) {
    struct Kind {
        ASIOSampleType type;
        unsigned bits;  // 0: float
        bool big;
    };
    const Kind kinds[] = {
        {ASIOSTInt16LSB, 16, false},   {ASIOSTInt16MSB, 16, true},    {ASIOSTInt24LSB, 24, false},
        {ASIOSTInt24MSB, 24, true},    {ASIOSTInt32LSB, 32, false},   {ASIOSTInt32MSB, 32, true},
        {ASIOSTInt32LSB16, 16, false}, {ASIOSTInt32MSB16, 16, true},  {ASIOSTInt32LSB18, 18, false},
        {ASIOSTInt32MSB18, 18, true},  {ASIOSTInt32LSB20, 20, false}, {ASIOSTInt32MSB20, 20, true},
        {ASIOSTInt32LSB24, 24, false}, {ASIOSTInt32MSB24, 24, true},  {ASIOSTFloat32LSB, 0, false},
        {ASIOSTFloat32MSB, 0, true},   {ASIOSTFloat64LSB, 0, false},  {ASIOSTFloat64MSB, 0, true}};
    for (const Kind& kind : kinds) {
        Bench bench;
        const auto plan = bench.drivers->add("A");
        plan->setOutputs(2, kind.type);
        plan->records = true;
        plan->wantsReady = kind.big;
        REQUIRE(bench.start());
        PipeReader player;
        startToPlay(player, bench, {1});
        const size_t bytes = core::sampleBytes(kind.type);
        std::vector<float> samples;
        std::vector<uint8_t> wanted;
        uint32_t random = 12345;
        for (size_t i = 0; i < 256 * 40; ++i) {
            random = random * 1664525 + 1013904223;
            uint64_t whole = 0;
            if (kind.bits > 0) {
                // A whole number that a float can hold, over the whole range of the type.
                auto value = static_cast<int32_t>(random);
                value = kind.bits < 32 ? value >> (32 - kind.bits) : static_cast<int32_t>(random & 0xFFFFFF00u);
                samples.push_back(static_cast<float>(value / std::pow(2.0, kind.bits - 1)));
                whole = static_cast<uint64_t>(int64_t{value});
            } else {
                samples.push_back(static_cast<float>(static_cast<int32_t>(random)) / 2147483648.0f);
                if (bytes == 4) {
                    std::memcpy(&whole, &samples.back(), 4);
                } else {
                    const double wide = samples.back();
                    std::memcpy(&whole, &wide, 8);
                }
            }
            for (size_t b = 0; b < bytes; ++b) {
                wanted.push_back(static_cast<uint8_t>(whole >> (8 * (kind.big ? bytes - 1 - b : b))));
            }
        }
        CHECK(player.play(1, 1, 0, 1, samples) && arrived(player));
        CHECK(plan->tick(40));
        std::vector<uint8_t> heard;
        bool quiet = true;
        for (const Plan::Heard& one : plan->heard) {
            heard.insert(heard.end(), one.bytes[1].begin(), one.bytes[1].end());
            for (const uint8_t byte : one.bytes[0]) quiet = quiet && byte == 0;
        }
        REQUIRE(heard.size() == wanted.size());
        const size_t from = fade(48000) * bytes;
        const bool same = std::equal(heard.begin() + static_cast<std::ptrdiff_t>(from), heard.end(),
                                     wanted.begin() + static_cast<std::ptrdiff_t>(from));
        if (!same) std::printf("    not the same: %s\n", core::sampleTypeName(kind.type));
        CHECK(same);
        CHECK(quiet && clean(*plan));
        // The driver is told once before it starts, and after each buffer.
        CHECK(plan->readies == (kind.big ? 41u : 0u));
    }
}

TEST(play_every_shape_of_card) {
    struct Shape {
        size_t inputs;
        size_t outputs;
        ASIOInt32 frames;
        double rate;
    };
    for (const Shape& shape : {Shape{0, 2, 256, 48000}, Shape{2, 1, 16, 192000}, Shape{64, 64, 64, 48000},
                               Shape{64, 64, 1024, 192000}, Shape{1, 128, 512, 96000}, Shape{2, 2, 8192, 44100},
                               Shape{8, 10, 441, 88200}, Shape{2, 2, 8192, 192000}}) {
        Bench bench;
        const auto plan = bench.drivers->add("A");
        plan->setInputs(shape.inputs, ASIOSTInt32LSB);
        plan->setOutputs(shape.outputs, ASIOSTInt32LSB);
        plan->frames = shape.frames;
        plan->rate = shape.rate;
        plan->records = true;
        REQUIRE(bench.start());
        PipeReader player;
        openToPlay(player, bench);
        CHECK(player.count("channels") == shape.inputs && player.count("outputs") == shape.outputs);
        CHECK(player.number("latency") == 300 && player.number("outputLatency") == 512);
        CHECK(player.text.find("outputs")->items.back().find("name")->string ==
              "Fake out " + std::to_string(shape.outputs));
        std::vector<uint32_t> all;
        for (size_t c = 0; c < shape.outputs; ++c) all.push_back(static_cast<uint32_t>(shape.outputs - 1 - c));
        REQUIRE(player.asks(choice("play", all), "playing"));
        REQUIRE(player.hearsPosition());
        CHECK(player.position.next == 0 && player.position.buffer == static_cast<uint32_t>(shape.frames));
        const auto frames = static_cast<size_t>(shape.frames);
        const size_t buffers = std::max<size_t>(4, 2000 / frames);
        uint64_t sent = 0;
        for (size_t i = 0; i < buffers; ++i) {
            // As FORMAT.md says it: after each position up to the next buffer and some milliseconds.
            const uint64_t until = player.position.next + frames + static_cast<uint64_t>(shape.rate * 0.005);
            REQUIRE(player.play(1, 1, sent, static_cast<uint32_t>(all.size()),
                                piece(all.size(), sent, static_cast<size_t>(until - sent))));
            sent = until;
            REQUIRE(arrived(player));
            REQUIRE(plan->tick());
            REQUIRE(player.hearsPosition());
            CHECK(player.position.next == (i + 1) * frames);
        }
        const size_t from = fade(shape.rate);
        bool same = true;
        for (size_t c = 0; c < shape.outputs; ++c) {
            const std::vector<float> heard = plan->heardFrom(c);
            REQUIRE(heard.size() == buffers * frames);
            for (size_t i = from; i < heard.size(); ++i) same = same && heard[i] == played(shape.outputs - 1 - c, i);
        }
        CHECK(same && clean(*plan));
    }
}

TEST(play_hole_late_twice_and_far_ahead) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    plan->records = true;
    REQUIRE(bench.start());
    PipeReader player;
    startToPlay(player, bench);
    const auto send = [&](uint64_t first, size_t frames, float value) {
        return player.play(1, 1, first, 2, level(2, frames, value));
    };
    CHECK(send(0, 1000, 0.25f) && send(1200, 800, 0.25f));  // a hole from 1000 to 1200
    CHECK(arrived(player) && plan->tick(4));
    CHECK(send(200, 500, 0.9f));           // all of it too late
    CHECK(send(900, 400, 0.9f));           // the end of it in time: from 1024 on
    CHECK(send(1700, 100, 0.5f));          // a second time
    CHECK(send(1024 + 48'001, 100, 0.9f)); // more than a second ahead
    CHECK(arrived(player) && plan->tick(4));
    const std::vector<float> heard = plan->heardFrom(0);
    REQUIRE(heard.size() == 2048);
    CHECK(isAll(heard, 96, 904, 0.25f) && isSilent(heard, 1000, 1024));
    CHECK(isAll(heard, 1024 + 96, 1200, 0.9f) && isAll(heard, 1300, 1700, 0.25f));
    CHECK(isAll(heard, 1700, 1800, 0.5f) && isAll(heard, 1800, 2000 - 96, 0.25f));
    CHECK(isSilent(heard, 2000, 2048));
    CHECK(plan->tick(400));
    CHECK(isSilent(plan->heardFrom(0), 2048, 1 << 20));  // the piece far ahead was not kept
}

TEST(play_two_players) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    plan->setOutputs(4, ASIOSTInt24LSB);
    plan->records = true;
    REQUIRE(bench.start());
    PipeReader one;
    PipeReader two;
    startToPlay(one, bench, {0, 1});
    startToPlay(two, bench, {2, 1});
    CHECK(two.number("set") == 1);  // each has numbers of its own
    std::vector<float> loud = level(2, 2048, 0.5f);
    for (size_t i = 1500; i < 2048; ++i) loud[i * 2 + 1] = 0.9f;
    std::vector<float> strange = level(2, 2048, 0.25f);
    for (size_t i = 1000; i < 1100; ++i) strange[i * 2 + 1] = std::nanf("");
    CHECK(one.play(1, 1, 0, 2, loud) && two.play(1, 1, 0, 2, strange));
    CHECK(arrived(one) && arrived(two) && plan->tick(8));
    CHECK(isAll(plan->heardFrom(0), 96, 2048, 0.5f));
    CHECK(isAll(plan->heardFrom(2), 96, 2048, 0.25f));
    CHECK(isSilent(plan->heardFrom(3), 0, 2048));
    const std::vector<float> both = plan->heardFrom(1);
    CHECK(isAll(both, 96, 1000, 0.75f) && isAll(both, 1000, 1100, 0.5f) && isAll(both, 1100, 1500, 0.75f));
    CHECK(isAll(both, 1500, 2048, static_cast<float>(8388607.0 / 8388608.0)));  // cut at full scale
    CHECK(soon([&] { return bench.status().playing == 2; }));

    // One has sent a second ahead and leaves. The other one is not concerned.
    CHECK(one.play(1, 1, 2048, 2, level(2, 40'000, 0.5f)) && two.play(1, 1, 2048, 2, level(2, 4096, 0.25f)));
    CHECK(arrived(one) && arrived(two) && plan->tick(4));
    REQUIRE(one.asks(R"({"do":"close"})", "left"));
    CHECK(plan->tick(4));
    const std::vector<float> after = plan->heardFrom(1);
    CHECK(isAll(after, 2048, 3072, 0.75f) && isAll(after, 3072 + 96, 4096, 0.25f));
    CHECK(isSilent(plan->heardFrom(0), 3072 + 96, 4096));
    CHECK(soon([&] { return bench.status().playing == 1; }));
}

// Every output that nobody plays on gets zeros in every buffer, from before the first one.
TEST(play_silence_is_the_default) {
    Bench bench;
    bench.options.silenceTime = 400;
    const auto plan = bench.drivers->add("A");
    plan->setOutputs(6, ASIOSTInt16LSB);
    plan->records = true;
    REQUIRE(bench.start());
    PipeReader player;
    openToPlay(player, bench);
    uint32_t stream = 1;
    uint32_t set = 0;
    std::set<size_t> used;
    const auto quiet = [&] {
        for (size_t c = 0; c < 6; ++c) {
            const std::vector<float> heard = plan->heardFrom(c, static_cast<int>(stream));
            if (heard.empty()) return false;
            if (!used.contains(c) && !isSilent(heard, 0, heard.size())) return false;
        }
        return plan->noise == 0 && plan->overrun == 0;
    };
    CHECK(plan->tick(5) && quiet());
    // Chooses, sends far ahead, chooses others: nothing of the first is left after the 2 ms.
    for (const std::vector<uint32_t>& channels : {std::vector<uint32_t>{1, 4}, {2, 4}, {5}, {1, 4}}) {
        REQUIRE(player.asks(choice("play", channels), "playing"));
        ++set;
        const uint64_t next = plan->position;
        const size_t before = plan->heardFrom(0).size();
        CHECK(plan->tick(1));
        for (size_t c = 0; c < 6; ++c) CHECK(isSilent(plan->heardFrom(c), before + 96, before + 256));
        CHECK(player.play(stream, set, next, static_cast<uint32_t>(channels.size()),
                          level(channels.size(), 30'000, 0.5f)));
        CHECK(arrived(player) && plan->tick(4));
        for (const uint32_t c : channels) used.insert(c);
        for (size_t c = 0; c < 6; ++c) {
            const bool on = std::find(channels.begin(), channels.end(), c) != channels.end();
            const std::vector<float> heard = plan->heardFrom(c);
            CHECK(on ? isAll(heard, before + 256 + 96, before + 1280, 0.5f) : isSilent(heard, before + 96, before + 1280));
        }
        CHECK(quiet());
    }
    REQUIRE(player.asks(R"({"do":"play","channels":[]})", "playing"));
    CHECK(player.count("channels") == 0 && player.number("set") == 5);
    const size_t stopped = plan->heardFrom(1).size();
    CHECK(plan->tick(20));
    for (size_t c = 0; c < 6; ++c) CHECK(isSilent(plan->heardFrom(c), stopped + 96, 1 << 20));
    CHECK(player.silent(100));  // and no positions any more

    // The same after each new opening, while the old sound would still be waiting.
    REQUIRE(player.asks(choice("play", {3}), "playing"));
    set = 6;
    REQUIRE(player.hearsPosition());
    used = {3};
    const auto again = [&](const char* why) {
        const uint64_t next = plan->position;
        CHECK(player.play(stream, set, next, 1, level(1, 40'000, 0.5f)) && arrived(player) && plan->tick(3));
        if (std::strcmp(why, "reopen") == 0) player.send(R"({"do":"reopen"})");
        if (std::strcmp(why, "reset") == 0) plan->say(kAsioResetRequest);
        if (std::strcmp(why, "rate") == 0) plan->sayRate(plan->rate == 48000 ? 96000 : 48000);
        REQUIRE(player.hears("closed"));
        CHECK(player.field("why") == why);
        REQUIRE(player.hears("opened"));
        CHECK(player.text.find("playable")->boolean && player.number("stream") == ++stream);
        REQUIRE(player.hearsPosition());
        CHECK(player.position.stream == stream && player.position.next == 0);
        // What it still sends for the old stream is passed over. The choice stays.
        CHECK(player.play(stream - 1, set, 0, 1, level(1, 2000, 0.9f)) && arrived(player) && plan->tick(4));
        CHECK(isSilent(plan->heardFrom(3, static_cast<int>(stream)), 0, 1024));
        CHECK(quiet());
        CHECK(player.play(stream, set, 1024, 1, level(1, 1024, 0.5f)) && arrived(player) && plan->tick(4));
        CHECK(isAll(plan->heardFrom(3, static_cast<int>(stream)), 1024 + 192, 2048, 0.5f) && quiet());
    };
    again("reopen");
    again("reset");
    again("rate");
    again("gone");
    again("rate");
    CHECK(plan->created == 6);
}

// --- positions ----------------------------------------------------------------------

TEST(play_positions) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    REQUIRE(bench.start());
    PipeReader player;
    const int64_t before = core::now();
    openToPlay(player, bench);
    CHECK(player.silent(50));  // nobody has chosen yet
    REQUIRE(player.asks(R"({"do":"play","channels":[1],"every":600,"id":"p"})", "playing"));
    CHECK(player.field("id") == "p" && player.number("set") == 1 && player.count("channels") == 1);
    REQUIRE(player.hearsPosition());
    CHECK(player.position.stream == 1 && player.position.buffer == 256 && player.position.next == 0);
    CHECK(player.position.time >= before && player.position.time <= core::now());  // when it was started
    for (int i = 1; i <= 12; ++i) {
        const int64_t called = core::now();
        CHECK(plan->tick());
        if (i % 3 != 0) {
            CHECK(player.silent(20));
            continue;
        }
        REQUIRE(player.hearsPosition());
        CHECK(player.position.next == static_cast<uint64_t>(i) * 256);
        CHECK(player.position.time >= called && player.position.time <= core::now());
    }
    // Without `every`, and with 0: each buffer.
    for (const char* play : {R"({"do":"play","channels":[1]})", R"({"do":"play","channels":[1],"every":0})"}) {
        REQUIRE(player.asks(play, "playing"));
        REQUIRE(player.hearsPosition());
        const uint64_t next = player.position.next;
        CHECK(next == plan->position);
        for (uint64_t i = 1; i <= 5; ++i) {
            CHECK(plan->tick());
            REQUIRE(player.hearsPosition());
            CHECK(player.position.next == next + i * 256);
        }
    }
    // The numbers are those of the inputs, and a hole of the card counts for both.
    REQUIRE(player.asks(R"({"do":"listen","channels":[0]})", "listening"));
    plan->records = true;
    CHECK(plan->tick(20));
    for (int i = 0; i < 2; ++i) {
        if (i == 1) plan->lose(480);
        CHECK(plan->tick());
        const uint64_t number = plan->position - 256;
        uint64_t heard = 0;
        uint64_t told = 0;
        while (heard != number || told != number + 256) {
            const PipeReader::Got got = player.next(2000);
            REQUIRE(got != PipeReader::Got::Nothing && got != PipeReader::Got::Ended);
            if (got == PipeReader::Got::Position) told = player.position.next;
            if (got != PipeReader::Got::Sound) continue;
            heard = player.sound.first;
            CHECK(player.sound.at(0, 0) == fakeSample(0, heard));
        }
    }
    CHECK(plan->tick(20));
    const uint64_t next = plan->position;
    CHECK(player.play(1, 3, next, 1, piece(1, next, 1000)) && arrived(player));
    plan->lose(300);
    CHECK(plan->tick(2));
    CHECK(plan->heardAt(1, next + 300 + 200) == played(0, next + 500));
}

TEST(play_an_ordinary_reader_gets_no_positions) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    REQUIRE(bench.start());
    PipeReader player;
    startToPlay(player, bench);
    PipeReader reader(bench.pipe());
    REQUIRE(reader.hears("hello"));
    REQUIRE(reader.asks(kOpen, "opened"));
    CHECK(reader.number("stream") == 1 && reader.text.find("playable")->boolean);
    CHECK(plan->tick(3));
    CHECK(reader.silent(100));
    CHECK(player.hearsPosition());
}

// --- who leaves ---------------------------------------------------------------------

// A process of its own that plays until it is killed. See main.cpp.
int playerMain(const std::wstring& pipe) {
    PipeReader player(pipe);
    if (!player.hears("hello") || !player.asks(kOpenToPlay, "opened") || !player.asks(kPlayBoth, "playing")) return 1;
    const auto stream = static_cast<uint32_t>(player.number("stream") > 0 ? player.number("stream") : 1);
    uint64_t sent = 0;
    while (player.next(20'000) == PipeReader::Got::Position) {
        // Nearly a second ahead, so that much would be heard if it were not let go.
        sent = std::max(sent, player.position.next);
        const uint64_t until = player.position.next + 45'000;
        if (until > sent && !player.play(stream, 1, sent, 2, level(2, static_cast<size_t>(until - sent), 0.5f))) break;
        sent = std::max(sent, until);
    }
    return 2;
}

TEST(play_silent_at_once_when_a_player_is_killed) {
    constexpr int kTimes = 10;
    uint64_t longest = 0;
    for (const ASIOInt32 frames : {64, 256, 1024}) {
        for (int i = 0; i < kTimes; ++i) {
            Bench bench;
            bench.options.silenceTime = 2000;
            const auto plan = bench.drivers->add("A");
            plan->frames = frames;
            plan->records = true;
            REQUIRE(bench.start());
            std::wstring line = L"\"" + besideThisProgram(L"core_tests.exe") + L"\" --player " + bench.pipe();
            STARTUPINFOW start{};
            start.cb = sizeof start;
            PROCESS_INFORMATION process{};
            REQUIRE(CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr,
                                   &start, &process));
            const bool opened = soon([&] { return plan->outputsOpen.load(); });
            PipeReader witness(bench.pipe());  // keeps the driver open
            const bool joined = opened && witness.hears("hello") && witness.asks(kOpen, "opened");
            CardClock clock(plan);
            const bool sounds = joined && soon([&] {
                const std::lock_guard<std::mutex> guard(plan->lock);
                return !plan->heard.empty() && plan->heard.back().bytes[0].back() != 0;
            });
            Sleep(static_cast<DWORD>(40 + i * 3));
            TerminateProcess(process.hProcess, 97);
            WaitForSingleObject(process.hProcess, 5000);
            const uint64_t killed = plan->position;
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
            REQUIRE(joined && sounds);
            Sleep(50);
            clock.stop();
            CHECK(plan->tick(50'000 / frames));  // longer than what it had sent ahead
            const std::vector<float> heard = plan->heardFrom(0);
            REQUIRE(heard.size() > killed + 48'000);
            size_t last = heard.size();
            while (last > 0 && heard[last - 1] == 0.0f) --last;
            // The buffer that was asked for next may still have been filled, then it goes down.
            CHECK(last <= killed + static_cast<uint64_t>(frames) + 96);
            const uint64_t after = last > killed ? last - killed : 0;
            longest = std::max(longest, after);
            CHECK(soon([&] { return bench.status().playing == 0; }));
            CHECK(clean(*plan));
        }
    }
    std::printf("    killed %d times, at most %llu frames heard after the end of the process\n", 3 * kTimes,
                static_cast<unsigned long long>(longest));
}

TEST(play_silent_at_once_when_the_pipe_breaks) {
    for (const bool closes : {false, true}) {
        uint64_t longest = 0;
        for (int i = 0; i < 20; ++i) {
            Bench bench;
            const auto plan = bench.drivers->add("A");
            plan->records = true;
            REQUIRE(bench.start());
            PipeReader witness(bench.pipe());
            PipeReader player;
            startToPlay(player, bench);
            REQUIRE(witness.hears("hello") && witness.asks(kOpen, "opened"));
            CardClock clock(plan);
            CHECK(player.play(1, 1, plan->position, 2, level(2, 47'000, 0.5f)) && arrived(player));
            Sleep(static_cast<DWORD>(30 + i));
            const uint64_t left = plan->position;
            if (closes) {
                player.send(R"({"do":"close"})");
            } else {
                // In the middle of a message that would go on.
                CHECK(player.sendBytes("OUT1\x18\x80\0\0\1\0\0\0\0\x10\0\0\2\0\0\0\1\0\0\0", 24));
                player.leave();
            }
            Sleep(60);
            clock.stop();
            const std::vector<float> heard = plan->heardFrom(0);
            size_t last = heard.size();
            while (last > 0 && heard[last - 1] == 0.0f) --last;
            CHECK(last > 0 && last <= left + 256 + 96);
            longest = std::max<uint64_t>(longest, last > left ? last - left : 0);
            CHECK(plan->tick(200));
            CHECK(isSilent(plan->heardFrom(0), last, 1 << 20));
        }
        std::printf("    %s: at most %llu frames after it\n", closes ? "closed" : "broken",
                    static_cast<unsigned long long>(longest));
    }
}

// --- opening the outputs ------------------------------------------------------------

TEST(play_outputs_are_added_while_others_listen) {
    Bench bench;
    bench.options.silenceTime = 2000;
    const auto plan = bench.drivers->add("A");
    plan->setInputs(8, ASIOSTInt32LSB);
    REQUIRE(bench.start());
    PipeReader reader(bench.pipe());
    PipeReader idle(bench.pipe());
    REQUIRE(reader.hears("hello") && reader.asks(kOpen, "opened"));
    CHECK(reader.count("outputs") == 2 && !reader.text.find("playable")->boolean);
    CHECK(!reader.text.find("outputLatency"));
    REQUIRE(reader.asks(R"({"do":"listen","channels":[3,0]})", "listening"));
    REQUIRE(idle.hears("hello"));
    CardClock clock(plan);
    for (int i = 0; i < 20; ++i) REQUIRE(reader.hearsSound());

    PipeReader player(bench.pipe());
    REQUIRE(player.hears("hello"));
    REQUIRE(player.asks(R"({"do":"open","driver":"A","outputs":true,"id":1})", "opened"));
    CHECK(player.number("id") == 1 && player.number("stream") == 2 && player.text.find("playable")->boolean);

    int64_t last = 0;
    PipeReader::Got got = PipeReader::Got::Sound;
    while (got == PipeReader::Got::Sound) {
        last = reader.sound.time;
        got = reader.next();
    }
    REQUIRE(got == PipeReader::Got::Text);
    CHECK(reader.field("is") == "closed" && reader.field("why") == "reopen" && reader.field("driver") == "A");
    REQUIRE(reader.next() == PipeReader::Got::Text);
    CHECK(reader.field("is") == "opened" && reader.number("stream") == 2 && reader.text.find("playable")->boolean);
    CHECK(!reader.text.find("id"));
    REQUIRE(reader.hearsSound());
    CHECK(reader.sound.stream == 2 && reader.sound.set == 1 && reader.sound.first == 0);
    CHECK(reader.sound.at(5, 0) == fakeSample(3, 5) && reader.sound.at(5, 1) == fakeSample(0, 5));
    std::printf("    the break: %.1f ms from the last buffer without to the first one with outputs (5.3 ms each)\n",
                static_cast<double>(reader.sound.time - last) / core::kMillisecond);
    CHECK(plan->created == 1 && plan->starts == 2);  // it stayed loaded
    CHECK(idle.silent(50));

    // From now on everybody comes and goes without a break.
    uint64_t next = reader.sound.first + 256;
    for (int i = 0; i < 5; ++i) {
        PipeReader another;
        startToPlay(another, bench);
        CHECK(another.position.stream == 2);
    }
    REQUIRE(player.asks(R"({"do":"close"})", "left"));
    for (int i = 0; i < 40; ++i) {
        REQUIRE(reader.hearsSound());
        CHECK(reader.sound.first == next);
        next += 256;
    }
    REQUIRE(reader.asks(kStatus, "opened"));
    CHECK(reader.text.find("playable")->boolean);  // open and silent as long as the driver runs
    CHECK(plan->starts == 2 && clean(*plan));
}

TEST(play_a_reader_that_listens_already_asks_for_outputs) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    REQUIRE(bench.start());
    PipeReader reader(bench.pipe());
    REQUIRE(reader.hears("hello") && reader.asks(kOpen, "opened"));
    REQUIRE(reader.asks(R"({"do":"play","channels":[0]})", "error"));
    CHECK(reader.field("code") == "no-outputs");
    REQUIRE(reader.asks(R"({"do":"play","channels":[]})", "playing"));  // to stop is always possible
    REQUIRE(reader.asks(R"({"do":"open","driver":"A","outputs":true,"id":2})", "closed"));
    CHECK(reader.field("why") == "reopen");
    REQUIRE(reader.hears("opened"));
    CHECK(reader.number("id") == 2 && reader.number("stream") == 2);
    // Once more is no harm.
    REQUIRE(reader.asks(R"({"do":"open","driver":"A","outputs":true,"id":3})", "opened"));
    CHECK(reader.number("id") == 3 && reader.number("stream") == 2);
    REQUIRE(reader.asks(R"({"do":"play","channels":[0]})", "playing"));
    CHECK(reader.number("set") == 2 && reader.hearsPosition());
    CHECK(plan->created == 1 && plan->starts == 2);
}

TEST(play_outputs_are_asked_for_while_the_driver_is_being_opened) {
    Bench bench;
    bench.options.answerTime = 3000;
    const auto plan = bench.drivers->add("A");
    plan->trouble = Plan::Trouble::StartHangs;
    REQUIRE(bench.start());
    PipeReader reader(bench.pipe());
    PipeReader player(bench.pipe());
    REQUIRE(reader.hears("hello") && player.hears("hello"));
    CHECK(reader.send(kOpen) && soon([&] { return plan->created == 1; }));
    CHECK(player.send(kOpenToPlay) && arrived(player));
    plan->trouble = Plan::Trouble::None;
    SetEvent(plan->letGo);
    REQUIRE(reader.hears("opened"));
    CHECK(reader.number("stream") == 1);
    REQUIRE(reader.hears("closed"));
    REQUIRE(reader.hears("opened"));
    REQUIRE(player.hears("opened"));
    CHECK(player.number("stream") == 2 && player.text.find("playable")->boolean);
}

TEST(play_who_asks_for_outputs_leaves_at_once) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    REQUIRE(bench.start());
    for (int i = 0; i < 60; ++i) {
        PipeReader reader;
        if (i % 2 == 1) {  // somebody listens, or nobody is there
            REQUIRE(reader.connect(bench.pipe()) && reader.hears("hello") && reader.asks(kOpen, "opened"));
        }
        {
            PipeReader player(bench.pipe());
            REQUIRE(player.hears("hello"));
            CHECK(player.send(kOpenToPlay));
            if (i % 3 == 0) CHECK(player.send(kPlayBoth));
            if (i % 5 == 0) Sleep(1);
        }
        if (i % 2 == 1) {
            CHECK(soon([&] { return bench.status().driver == core::Status::Driver::Open && plan->tick(); }));
        }
    }
    CHECK(soon([&] { return plan->alive == 0; }));
    PipeReader player;
    startToPlay(player, bench);
    CHECK(clean(*plan));
}

TEST(play_outputs_wait_for_the_settings_window) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    plan->trouble = Plan::Trouble::PanelStays;
    REQUIRE(bench.start());
    PipeReader reader(bench.pipe());
    REQUIRE(reader.hears("hello") && reader.asks(kOpen, "opened"));
    REQUIRE(reader.asks(R"({"do":"panel"})", "panel"));
    PipeReader player(bench.pipe());
    REQUIRE(player.hears("hello") && player.asks(kOpenToPlay, "error"));
    CHECK(player.field("code") == "failed");
    plan->trouble = Plan::Trouble::None;
    SetEvent(plan->letGo);
    CHECK(soon([&] { return player.asks(kOpenToPlay, "opened", 1000) || player.field("is") != "error"; }));
    CHECK(plan->starts == 2);
}

TEST(play_a_driver_that_does_not_start_with_outputs) {
    for (const bool atStart : {false, true}) {
        const TestFolder folder;
        Bench bench;
        bench.options.log = std::make_shared<core::Log>(folder.path);
        const auto plan = bench.drivers->add("A");
        (atStart ? plan->startWithOutputsAnswer : plan->buffersWithOutputsAnswer) = ASE_InvalidMode;
        REQUIRE(bench.start());
        PipeReader reader(bench.pipe());
        REQUIRE(reader.hears("hello") && reader.asks(kOpen, "opened"));
        REQUIRE(reader.asks(R"({"do":"listen"})", "listening"));
        CHECK(plan->tick());
        REQUIRE(reader.hearsSound());

        PipeReader player(bench.pipe());
        REQUIRE(player.hears("hello"));
        REQUIRE(player.asks(R"({"do":"open","driver":"A","outputs":true,"id":5})", "opened"));
        CHECK(!player.text.find("id") && !player.text.find("playable")->boolean);
        CHECK(player.count("outputs") == 2 && !player.text.find("outputLatency"));
        REQUIRE(player.hears("error"));
        CHECK(player.field("code") == "no-outputs" && player.number("id") == 5 && !player.field("text").empty());

        // The reader goes on.
        REQUIRE(reader.hears("closed"));
        CHECK(reader.field("why") == "reopen");
        REQUIRE(reader.hears("opened"));
        CHECK(reader.number("stream") == 2 && !reader.text.find("playable")->boolean);
        CHECK(plan->tick());
        REQUIRE(reader.hearsSound());
        CHECK(reader.sound.stream == 2 && reader.sound.first == 0 && reader.sound.at(7, 1) == fakeSample(1, 7));

        // No second try, whoever asks: no break for the one who listens.
        CHECK(plan->triesWithOutputs == 1);
        REQUIRE(player.asks(R"({"do":"play","channels":[0]})", "error"));
        CHECK(player.field("code") == "no-outputs");
        for (int i = 0; i < 3; ++i) {
            PipeReader another(bench.pipe());
            REQUIRE(another.hears("hello") && another.asks(kOpenToPlay, "opened"));
            CHECK(!another.text.find("playable")->boolean);
            REQUIRE(another.hears("error"));
            CHECK(another.field("code") == "no-outputs");
        }
        CHECK(plan->tick());
        REQUIRE(reader.hearsSound());
        CHECK(reader.sound.first == 256 && plan->triesWithOutputs == 1 && plan->created == 1);

        // After `reopen` it is tried again, also in vain, and then it works.
        for (const bool works : {false, true}) {
            if (works) plan->startWithOutputsAnswer = plan->buffersWithOutputsAnswer = ASE_OK;
            REQUIRE(reader.asks(R"({"do":"reopen","id":6})", "closed"));
            REQUIRE(reader.hears("opened"));
            CHECK(reader.number("id") == 6 && reader.text.find("playable")->boolean == works);
            REQUIRE(player.hears("closed"));
            REQUIRE(player.hears("opened"));
            CHECK(player.text.find("playable")->boolean == works);
            CHECK(plan->triesWithOutputs == (works ? 3 : 2));
            CHECK(player.silent(50));
        }
        REQUIRE(player.asks(R"({"do":"play","channels":[0]})", "playing"));
        CHECK(clean(*plan));
        CHECK(bench.options.log->text().find("does not start with its outputs: The card does not feel like it. It goes "
                                             "on with its inputs alone.") != std::string::npos);
    }
}

TEST(play_a_driver_that_outputs_break) {
    // It fails with outputs, and then it does not even start as it did before.
    Bench bench;
    const auto plan = bench.drivers->add("A");
    plan->startWithOutputsAnswer = ASE_HWMalfunction;
    plan->brokenByOutputs = true;
    REQUIRE(bench.start());
    PipeReader reader(bench.pipe());
    PipeReader player(bench.pipe());
    REQUIRE(reader.hears("hello") && reader.asks(kOpen, "opened"));
    REQUIRE(reader.asks(R"({"do":"listen"})", "listening"));
    REQUIRE(player.hears("hello") && player.asks(kOpenToPlay, "error"));
    CHECK(player.field("code") == "in-use" && player.field("text") == plan->words);
    REQUIRE(reader.hears("closed"));
    CHECK(reader.field("why") == "reopen");
    REQUIRE(reader.hears("closed"));
    CHECK(reader.field("why") == "gone");
    // Loaded anew it runs, and is left in peace.
    REQUIRE(reader.hears("opened"));
    CHECK(!reader.text.find("playable")->boolean && plan->created == 2 && plan->triesWithOutputs == 1);
    CHECK(plan->tick());
    REQUIRE(reader.hearsSound());
    REQUIRE(player.asks(kOpenToPlay, "opened"));
    REQUIRE(player.hears("error"));
    CHECK(player.field("code") == "no-outputs" && plan->triesWithOutputs == 1);
}

TEST(play_a_driver_that_hangs_with_outputs) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    plan->trouble = Plan::Trouble::OutputsHang;
    REQUIRE(bench.start());
    PipeReader reader(bench.pipe());
    PipeReader player(bench.pipe());
    REQUIRE(reader.hears("hello") && reader.asks(kOpen, "opened"));
    REQUIRE(reader.asks(R"({"do":"listen"})", "listening"));
    REQUIRE(player.hears("hello") && player.asks(kOpenToPlay, "error"));
    CHECK(player.field("code") == "failed");
    REQUIRE(reader.hears("closed"));
    REQUIRE(reader.hears("closed"));
    CHECK(reader.field("why") == "gone");
    CHECK(reader.asks(kStatus, "closed", 200));
    SetEvent(plan->letGo);
    REQUIRE(reader.hears("opened"));
    CHECK(!reader.text.find("playable")->boolean && plan->triesWithOutputs == 1);
    CHECK(plan->tick());
    REQUIRE(reader.hearsSound());
}

TEST(play_a_card_without_outputs_or_with_strange_ones) {
    for (const bool strange : {false, true}) {
        Bench bench;
        const auto plan = bench.drivers->add("A");
        plan->setOutputs(strange ? 2 : 0, ASIOSTDSDInt8MSB1);
        REQUIRE(bench.start());
        PipeReader player(bench.pipe());
        REQUIRE(player.hears("hello") && player.asks(R"({"do":"open","driver":"A","outputs":true,"id":9})", "opened"));
        CHECK(player.count("outputs") == (strange ? 2u : 0u) && !player.text.find("playable")->boolean);
        REQUIRE(player.hears("error"));
        CHECK(player.field("code") == "no-outputs" && player.number("id") == 9);
        REQUIRE(player.asks(kPlayBoth, "error"));
        CHECK(player.field("code") == "no-outputs");
        // It has the driver open all the same.
        REQUIRE(player.asks(R"({"do":"listen","channels":[1]})", "listening"));
        CHECK(plan->tick());
        REQUIRE(player.hearsSound());
        CHECK(plan->triesWithOutputs == (strange ? 1 : 0));
        REQUIRE(player.asks(kOpenToPlay, "opened"));
        REQUIRE(player.hears("error"));
        CHECK(player.silent(50) && plan->created == 1 && plan->starts == 1);
        REQUIRE(player.asks(R"({"do":"close"})", "left"));
        REQUIRE(player.hears("closed"));
    }
}

TEST(play_a_card_with_outputs_only) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    plan->setInputs(0, ASIOSTInt16LSB);
    plan->records = true;
    REQUIRE(bench.start());
    PipeReader player(bench.pipe());
    REQUIRE(player.hears("hello"));
    REQUIRE(player.asks(kOpen, "error"));  // as before
    CHECK(player.field("code") == "failed" && player.field("text") == "This driver has no inputs.");
    plan->startWithOutputsAnswer = ASE_NotPresent;
    REQUIRE(player.asks(kOpenToPlay, "error"));
    CHECK(player.field("code") == "in-use" && player.field("text") == plan->words);
    plan->startWithOutputsAnswer = ASE_OK;
    REQUIRE(player.asks(kOpenToPlay, "opened"));
    CHECK(player.count("channels") == 0);
    REQUIRE(player.asks(R"({"do":"listen"})", "listening"));
    REQUIRE(player.asks(kPlayBoth, "playing"));
    REQUIRE(player.hearsPosition());
    CHECK(player.play(1, 1, 0, 2, piece(2, 0, 1024)) && arrived(player) && plan->tick(4));
    const std::vector<float> heard = plan->heardFrom(1, 1);
    REQUIRE(heard.size() == 1024);
    CHECK(heard[500] == played(1, 500));
    // Another one may join it without asking for outputs.
    PipeReader reader(bench.pipe());
    CHECK(reader.hears("hello") && reader.asks(kOpen, "opened"));
}

TEST(play_outputs_come_back_when_somebody_wants_them) {
    Bench bench;
    bench.options.silenceTime = 300;
    const auto plan = bench.drivers->add("A");
    REQUIRE(bench.start());
    PipeReader reader(bench.pipe());
    REQUIRE(reader.hears("hello"));
    {
        PipeReader player;
        startToPlay(player, bench);
        REQUIRE(reader.asks(kOpen, "opened"));
        // The card is pulled and comes back. The player has its choice, and nothing else to do.
        plan->startAnswer = ASE_HWMalfunction;
        REQUIRE(reader.hears("closed"));
        CHECK(reader.field("why") == "gone");
        CHECK(soon([&] { return plan->created >= 4; }));
        REQUIRE(player.hears("closed"));
        REQUIRE(player.asks(R"({"do":"play","channels":[1]})", "playing"));  // even now
        REQUIRE(player.asks(R"({"do":"play","channels":[7]})", "error"));
        CHECK(player.field("code") == "bad-command");
        plan->startAnswer = ASE_OK;
        REQUIRE(reader.hears("opened"));
        CHECK(reader.text.find("playable")->boolean);
        REQUIRE(player.hears("opened"));
        REQUIRE(player.hearsPosition());
        const uint32_t stream = player.position.stream;
        plan->records = true;
        const int start = plan->starts;
        CHECK(player.play(stream, 2, 0, 1, piece(1, 0, 1024)) && arrived(player) && plan->tick(4));
        CHECK(plan->heardAt(1, 600, start) == played(0, 600) && plan->heardAt(0, 600, start) == 0);
    }
    // Nobody who is left has asked for outputs: the next time they stay closed.
    CHECK(soon([&] { return bench.status().readers == 1; }));
    REQUIRE(reader.asks(R"({"do":"reopen"})", "closed"));
    REQUIRE(reader.hears("opened"));
    CHECK(!reader.text.find("playable")->boolean);
    // Who plays without having asked for them wants them too.
    PipeReader player;
    openToPlay(player, bench);
    REQUIRE(reader.hears("closed"));
    REQUIRE(reader.hears("opened"));
    REQUIRE(reader.asks(R"({"do":"play","channels":[0]})", "playing"));
    player.leave();
    CHECK(soon([&] { return bench.status().readers == 1; }));
    REQUIRE(reader.asks(R"({"do":"reopen"})", "closed"));
    REQUIRE(reader.hears("opened"));
    CHECK(reader.text.find("playable")->boolean);
    CHECK(clean(*plan));
}

// --- what goes wrong ----------------------------------------------------------------

TEST(play_commands_that_cannot_be_done) {
    Bench bench;
    bench.drivers->add("A");
    bench.drivers->add("B");
    REQUIRE(bench.start());
    PipeReader player(bench.pipe());
    REQUIRE(player.hears("hello"));
    const auto fails = [&](const char* json, const char* code) {
        return player.asks(json, "error") && player.field("code") == code && !player.field("text").empty();
    };
    CHECK(fails(kPlayBoth, "not-open"));
    CHECK(fails(R"({"do":"open","driver":"Nobody","outputs":true})", "unknown-driver"));
    REQUIRE(player.asks(kOpenToPlay, "opened"));
    CHECK(fails(R"({"do":"open","driver":"B","outputs":true})", "other-driver"));
    CHECK(fails(R"({"do":"play","channels":[2]})", "bad-command"));
    CHECK(fails(R"({"do":"play","channels":[1,1]})", "bad-command"));
    CHECK(fails(R"({"do":"play"})", "bad-command"));
    REQUIRE(player.asks(kPlayBoth, "playing"));
    CHECK(player.number("set") == 1);  // what failed did not count
}

TEST(play_rubbish_ends_one_connection_only) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    plan->records = true;
    REQUIRE(bench.start());
    PipeReader good;
    startToPlay(good, bench, {0});
    CHECK(good.play(1, 1, 0, 1, level(1, 48'000, 0.25f)) && arrived(good));
    const auto out = [](uint32_t length, uint32_t stream, uint32_t frames, uint32_t channels, uint32_t set,
                        uint64_t first, size_t bytes) {
        core::PlayHead head;
        head.stream = stream;
        head.set = set;
        head.first = first;
        std::vector<uint8_t> message = core::playMessage(head);
        std::memcpy(message.data() + 4, &length, 4);
        std::memcpy(message.data() + 12, &frames, 4);
        std::memcpy(message.data() + 16, &channels, 4);
        message.resize(message.size() + bytes, 0x3F);
        return message;
    };
    const uint64_t last = std::numeric_limits<uint64_t>::max();
    struct Case {
        std::vector<uint8_t> bytes;
        bool ends;
    };
    const Case cases[] = {
        {out(0xFFFFFFFF, 1, 1, 2, 1, 0, 8), true},
        {out(16 * 1024 * 1024 + 1, 1, 1, 2, 1, 0, 8), true},
        {out(23, 1, 0, 0, 1, 0, 0), true},
        {out(24 + 8, 1, 2, 2, 1, 0, 8), true},
        {out(24 + 8, 1, 0xFFFFFFFF, 0xFFFFFFFF, 1, 0, 8), true},
        {out(24, 1, 0x80000000, 2, 1, 0, 0), true},
        {out(24 + 12, 1, 1, 3, 1, 0, 12), true},       // more channels than it has chosen
        {out(24 + 4, 1, 1, 1, 1, 0, 4), true},         // and fewer
        {out(24 + 8, 1, 1, 2, 1, last, 8), false},
        {out(24 + 800, 1, 100, 2, 1, last - 50, 800), false},
        {out(24 + 8, 1, 1, 2, 1, last / 2, 8), false},
        {out(24 + 8, 0xFFFFFFFF, 1, 2, 1, 0, 8), false},
        {out(24 + 4, 1, 1, 1, 7, 0, 4), false},        // for another choice
        {out(24, 1, 0, 2, 1, 0, 0), false},
    };
    for (const Case& one : cases) {
        PipeReader bad;
        startToPlay(bad, bench, {1, 0});
        CHECK(bad.sendBytes(one.bytes.data(), one.bytes.size()));
        CHECK(one.ends ? bad.ended() : arrived(bad));
        CHECK(plan->tick(2));
    }
    const std::vector<float> heard = plan->heardFrom(0);
    CHECK(heard.size() == std::size(cases) * 512 && isAll(heard, 96, heard.size(), 0.25f));
    CHECK(isSilent(plan->heardFrom(1), 0, heard.size()));
    // Somebody who has never chosen anything.
    PipeReader curious;
    openToPlay(curious, bench);
    CHECK(curious.play(1, 0, 0, 2, level(2, 100, 0.9f)) && curious.play(1, 1, 0, 2, level(2, 100, 0.9f)));
    CHECK(arrived(curious) && plan->tick());
    CHECK(isSilent(plan->heardFrom(1), 0, 1 << 20));
}

TEST(play_rubbish_of_all_kinds) {
    // Bytes nobody has thought of, a good head now and then among them.
    Bench bench;
    const auto plan = bench.drivers->add("A");
    REQUIRE(bench.start());
    PipeReader good;
    startToPlay(good, bench);
    uint32_t random = 99;
    const auto dice = [&random](uint32_t sides) {
        random = random * 1664525 + 1013904223;
        return (random >> 8) % sides;
    };
    const uint32_t odd[] = {0, 1, 2, 3, 4, 255, 256, 511, 512, 513, 65535, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF};
    for (int round = 0; round < 300; ++round) {
        PipeReader bad;
        startToPlay(bad, bench);
        std::vector<uint8_t> bytes;
        for (int part = 0; part < 8; ++part) {
            core::PlayHead head;
            head.stream = dice(4) == 0 ? odd[dice(14)] : 1;
            head.set = dice(4) == 0 ? odd[dice(14)] : 1;
            head.first = dice(3) == 0 ? ~0ull - dice(300) : dice(3) == 0 ? dice(60'000) : uint64_t{plan->position};
            head.channels = 2;
            head.frames = dice(400);
            std::vector<uint8_t> message = core::playMessage(head);
            for (size_t i = 32; i < message.size(); ++i) message[i] = static_cast<uint8_t>(dice(256));
            if (dice(4) == 0) std::memcpy(message.data() + 4 * (1 + dice(4)), &odd[dice(14)], 4);
            bytes.insert(bytes.end(), message.begin(), message.end());
        }
        bad.sendBytes(bytes.data(), bytes.size());
        if (dice(2) == 0) plan->tick();
    }
    CHECK(arrived(good) && plan->tick(10) && clean(*plan));
}

TEST(play_a_choice_changed_without_end) {
    // Faster than the driver can end what played before, with 64 channels each time.
    Bench bench;
    const auto plan = bench.drivers->add("A");
    plan->setOutputs(64, ASIOSTInt32LSB);
    plan->rate = 192000;
    plan->records = true;
    REQUIRE(bench.start());
    PipeReader good;
    startToPlay(good, bench, {5});
    CHECK(good.play(1, 1, 0, 1, level(1, 150'000, 0.25f)) && arrived(good));
    PipeReader restless;
    openToPlay(restless, bench);
    std::vector<uint32_t> all;
    for (uint32_t c = 0; c < 64; ++c) all.push_back(c);
    const std::string play = choice("play", all);
    std::string flood;
    for (int i = 0; i < 300; ++i) {
        const auto length = static_cast<uint32_t>(play.size());
        flood += "TEXT" + std::string(reinterpret_cast<const char*>(&length), 4) + play;
    }
    std::thread sender([&] { CHECK(restless.sendBytes(flood.data(), flood.size())); });
    int64_t longest = 0;
    for (int i = 0; i < 400; ++i) {
        CHECK(plan->tick());
        const int64_t before = core::now();
        CHECK(arrived(good));  // the thread of the server is not held up by it
        longest = std::max(longest, core::now() - before);
    }
    sender.join();
    std::printf("    another player waited at most %.1f ms\n", static_cast<double>(longest) / core::kMillisecond);
    CHECK(isAll(plan->heardFrom(5), 400, 400 * 256, 0.25f));
    CHECK(soon([&] { return plan->tick() && restless.next(10) != PipeReader::Got::Ended && restless.number("set") == 300; }));
}

TEST(play_a_player_that_hangs_or_is_slow_holds_up_nobody) {
    Bench bench;
    bench.options.silenceTime = 2000;
    const auto plan = bench.drivers->add("A");
    plan->frames = 128;
    plan->setOutputs(4, ASIOSTFloat32LSB);
    plan->records = true;
    REQUIRE(bench.start());
    PipeReader good;
    PipeReader hangs;
    PipeReader floods;
    PipeReader slow;
    PipeReader listens(bench.pipe());
    startToPlay(good, bench, {0});
    startToPlay(hangs, bench, {1});
    startToPlay(floods, bench, {2});
    startToPlay(slow, bench, {3});
    REQUIRE(listens.hears("hello") && listens.asks(kOpen, "opened") && listens.asks(R"({"do":"listen"})", "listening"));
    // This one sends the beginning of a message and never anything again. It reads nothing either.
    CHECK(hangs.sendBytes("OUT1\x18\x80\0\0\1\0\0\0\0\x10\0\0\2\0\0\0\1\0\0\0", 24));
    std::atomic<bool> end{false};
    std::thread flood([&] {  // and this one sends without looking, as much as goes through
        const std::vector<float> samples = level(1, 16'000, 0.1f);
        while (!end) floods.play(1, 1, 0, 1, samples);
    });
    std::thread drip([&] {
        while (!end) {
            slow.sendBytes("T", 0);
            Sleep(50);
        }
    });
    CardClock clock(plan);
    uint64_t sent = 0;
    uint64_t first = 0;
    uint64_t gaps = 0;
    uint64_t next = 0;
    std::thread ears([&] {
        while (!end && listens.next(1000) == PipeReader::Got::Sound) {
            if (next != 0 && listens.sound.first != next) ++gaps;
            next = listens.sound.first + 128;
        }
    });
    const ULONGLONG until = GetTickCount64() + 4000;
    while (GetTickCount64() < until && good.hearsPosition()) {
        if (sent == 0) first = sent = good.position.next + 480;
        const uint64_t to = good.position.next + 128 + 720;
        if (to > sent) CHECK(good.play(1, 1, sent, 1, piece(1, sent, static_cast<size_t>(to - sent))));
        sent = std::max(sent, to);
    }
    clock.stop();
    end = true;
    flood.join();
    drip.join();
    ears.join();
    const std::vector<float> heard = plan->heardFrom(0);
    uint64_t wrong = 0;
    for (size_t i = static_cast<size_t>(first) + 96; i + 128 < heard.size(); ++i) wrong += heard[i] != played(0, i);
    std::printf("    %zu frames played, %llu wrong, %llu gaps for who listens, the longest call %.0f us\n", heard.size(),
                static_cast<unsigned long long>(wrong), static_cast<unsigned long long>(gaps),
                static_cast<double>(clock.longest) / 10);
    CHECK(heard.size() > 3 * 48'000 && wrong == 0 && gaps == 0);
}

TEST(play_a_player_that_does_not_read) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    REQUIRE(bench.start());
    PipeReader player;
    startToPlay(player, bench);
    CHECK(plan->tick(8000));  // more than 40 seconds
    Sleep(100);
    int count = 0;
    while (player.position.next < 8000 * 256) {
        REQUIRE(player.hearsPosition());
        ++count;
    }
    std::printf("    %d positions for 8000 buffers\n", count);
    CHECK(count <= 3);
}

TEST(play_the_program_ends_while_a_player_reads_nothing) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    REQUIRE(bench.start());
    PipeReader player;
    PipeReader other;
    startToPlay(player, bench);
    startToPlay(other, bench);
    CHECK(plan->tick(50));
    Sleep(50);
    // One goes with unread positions, and its end of the pipe serves the next one.
    other.leave();
    PipeReader next;
    startToPlay(next, bench);
    CHECK(next.position.next == 50 * 256 && plan->tick() && next.hearsPosition());
    CHECK(plan->tick(5));
    const ULONGLONG before = GetTickCount64();
    bench.server->stop();
    CHECK(GetTickCount64() - before < 1500);
    REQUIRE(player.hears("closed"));  // what was written can still be read
    CHECK(player.field("why") == "quit" && player.ended());
    CHECK(plan->alive == 0);
}

TEST(play_a_driver_that_calls_twice_at_once_or_after_its_end) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    plan->records = true;
    REQUIRE(bench.start());
    PipeReader player;
    startToPlay(player, bench);
    CHECK(player.play(1, 1, 0, 2, level(2, 40'000, 0.5f)) && arrived(player) && plan->tick(4));
    // While the driver is being closed it goes on calling. It gets silence.
    plan->trouble = Plan::Trouble::StopHangs;
    REQUIRE(player.asks(R"({"do":"close"})", "left"));
    REQUIRE(player.hears("closed"));
    Sleep(100);
    const size_t before = plan->heardFrom(0).size();
    CHECK(plan->tick(4));
    const std::vector<float> heard = plan->heardFrom(0);
    REQUIRE(heard.size() == before + 1024);
    CHECK(isSilent(heard, before, heard.size()) && clean(*plan));
}

// --- all that was there before ------------------------------------------------------

// What a reader of version 0.9.0 gets, word by word. The list was written down from 0.9.0;
// only names that are new in known messages are taken out before it is compared.
TEST(play_a_reader_that_knows_nothing_of_outputs_sees_what_it_saw) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    REQUIRE(bench.start());
    PipeReader reader(bench.pipe());
    std::vector<std::string> seen;
    const auto hear = [&](int count) {
        for (int i = 0; i < count; ++i) {
            const PipeReader::Got got = reader.next(2000);
            if (got == PipeReader::Got::Sound) {
                seen.push_back("sound " + std::to_string(reader.sound.stream) + " " + std::to_string(reader.sound.set) +
                               " " + std::to_string(reader.sound.channels) + " " + std::to_string(reader.sound.frames) +
                               " " + std::to_string(reader.sound.first));
            } else if (got == PipeReader::Got::Text) {
                std::string text = reader.raw;
                for (const char* begin : {",\"plays\":", ",\"outputs\":"}) {
                    const size_t at = text.find(begin);
                    if (at != std::string::npos) text = text.substr(0, at) + "}";
                }
                seen.push_back(text);
            } else {
                seen.push_back("nothing");
            }
        }
    };
    const auto ask = [&](const char* json, int count) {
        reader.send(json);
        hear(count);
    };
    hear(1);
    ask(R"({"do":"list","id":1})", 1);
    ask(R"({"do":"status"})", 1);
    ask(R"({"do":"listen"})", 1);
    ask(R"({"do":"open","driver":"A","id":"x"})", 1);
    ask(R"({"do":"listen"})", 1);
    plan->tick(2);
    hear(2);
    ask(R"({"do":"listen","channels":[1]})", 1);
    plan->tick(20);
    hear(20);
    plan->lose(480);
    plan->tick();
    hear(2);
    ask(R"({"do":"panel"})", 1);
    ask(R"({"do":"reopen","id":2})", 2);
    plan->tick();
    hear(1);
    plan->sayRate(44100);
    hear(2);
    plan->say(kAsioResetRequest);
    hear(2);
    ask(R"({"do":"listen","channels":[2]})", 1);
    ask(R"({"do":"fly"})", 1);
    ask(R"({"do":"status"})", 1);
    ask(R"({"do":"close"})", 2);
    hear(1);

    const std::string shape = R"("rate":48000,"buffer":256,"latency":300,"channels":[{"name":"Fake 1"},{"name":"Fake 2"}]})";
    const std::string slower = R"("rate":44100,"buffer":256,"latency":300,"channels":[{"name":"Fake 1"},{"name":"Fake 2"}]})";
    std::vector<std::string> wanted = {
        R"({"is":"hello","format":1,"program":"Test","version":"1.2.3"})",
        R"({"is":"list","id":1,"drivers":["A"]})",
        R"({"is":"closed","driver":"","why":"left"})",
        R"({"is":"error","code":"not-open","text":"This connection has no driver open."})",
        R"({"is":"opened","id":"x","driver":"A","stream":1,)" + shape,
        R"({"is":"listening","set":1,"channels":[0,1]})",
        "sound 1 1 2 256 0",
        "sound 1 1 2 256 256",
        R"({"is":"listening","set":2,"channels":[1]})",
    };
    for (int i = 2; i < 22; ++i) wanted.push_back("sound 1 2 1 256 " + std::to_string(i * 256));
    for (const std::string& more : std::vector<std::string>{
             R"({"is":"lost","where":"card","frames":480})",
             "sound 1 2 1 256 6112",
             R"({"is":"panel"})",
             R"({"is":"closed","driver":"A","why":"reopen"})",
             R"({"is":"opened","id":2,"driver":"A","stream":2,)" + shape,
             "sound 2 2 1 256 0",
             R"({"is":"closed","driver":"A","why":"rate"})",
             R"({"is":"opened","driver":"A","stream":3,)" + slower,
             R"({"is":"closed","driver":"A","why":"reset"})",
             R"({"is":"opened","driver":"A","stream":4,)" + slower,
             R"({"is":"error","code":"bad-command","text":"There is no channel 2. The driver has 2, and the first one is 0."})",
             R"({"is":"error","code":"bad-command","text":"This command is not known."})",
             R"({"is":"opened","driver":"A","stream":4,)" + slower,
             R"({"is":"left"})",
             R"({"is":"closed","driver":"A","why":"left"})",
             "nothing",
         }) {
        wanted.push_back(more);
    }
    for (size_t i = 0; i < std::max(seen.size(), wanted.size()); ++i) {
        const std::string got = i < seen.size() ? seen[i] : "-";
        const std::string should = i < wanted.size() ? wanted[i] : "-";
        if (got != should) std::printf("    %zu: %s\n    instead of: %s\n", i, got.c_str(), should.c_str());
        CHECK(got == should);
    }
    // And its card was asked for nothing else than before.
    CHECK(plan->triesWithOutputs == 0 && plan->readies == 0);
}

TEST(play_writes_the_log) {
    const TestFolder folder;
    Bench bench;
    bench.options.log = std::make_shared<core::Log>(folder.path);
    const auto plan = bench.drivers->add("A");
    plan->setOutputs(20, ASIOSTInt32LSB);
    REQUIRE(bench.start());
    PipeReader reader(bench.pipe());
    REQUIRE(reader.hears("hello") && reader.asks(kOpen, "opened"));
    {
        PipeReader player;
        startToPlay(player, bench, {0, 2});
        CHECK(plan->tick(4) && arrived(player));
        CHECK(player.play(2, 1, 0, 2, level(2, 480, 0.5f)) && arrived(player));
    }
    CHECK(soon([&] { return bench.status().playing == 0; }));
    std::vector<uint32_t> all;
    for (uint32_t c = 0; c < 20; ++c) all.push_back(c);
    REQUIRE(reader.asks(choice("play", all), "closed"));
    REQUIRE(reader.hears("opened"));
    REQUIRE(reader.hears("playing"));
    REQUIRE(reader.asks(R"({"do":"play","channels":[]})", "playing"));
    const std::string text = bench.options.log->text();
    for (const char* line : {"\"A\" is stopped for a moment, to be started with its outputs.\r\n",
                             "  Its outputs are open too: 20, latency 512, Int32LSB.\r\n",
                             "Reader 2 plays on outputs 1, 3.\r\n",
                             "Reader 2 plays no more. 480 of its frames came too late.\r\n",
                             "Reader 1 plays on 20 outputs.\r\n", "Reader 1 plays no more.\r\n"}) {
        const bool there = text.find(line) != std::string::npos;
        if (!there) std::printf("    not in the log: %s", line);
        CHECK(there);
    }
    if (check::failures() > 0) std::printf("%s", text.c_str());
}
