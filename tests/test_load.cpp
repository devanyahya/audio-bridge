// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// A minute of sound while every processor is busy, and a minute with two clocks that do not
// agree. Not run with the others: core_tests long_

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "bench.h"
#include "check.h"
#include "core/clock.h"
#include "core/log.h"
#include "core/priority.h"
#include "pipe_reader.h"

namespace {

// What one reader got.
struct Account {
    uint64_t frames = 0;
    uint64_t lostByCard = 0;
    uint64_t lostByReader = 0;
    uint64_t gaps = 0;     // frames missing without a word
    uint64_t wrong = 0;    // buffers with other sound than the card gave
    int64_t longest = 0;   // from the driver's call to the reader, in 100 ns
    double all = 0;
    uint64_t buffers = 0;

    void print(const char* who) const {
        std::printf("    %s: %.1f s of sound, lost: card %llu, reader %llu, without a word %llu; "
                    "on the way %.2f ms, at most %.1f ms\n",
                    who, static_cast<double>(frames) / 48000, static_cast<unsigned long long>(lostByCard),
                    static_cast<unsigned long long>(lostByReader), static_cast<unsigned long long>(gaps),
                    buffers ? all / static_cast<double>(buffers) / 10'000 : 0.0, static_cast<double>(longest) / 10'000);
    }
};

void listen(const Bench& bench, bool raised, std::atomic<int>& ready, const std::atomic<bool>& stop, Account& account) {
    // A program for sound raises the thread it reads with; an ordinary one does not.
    const std::unique_ptr<core::SoundPriority> priority = raised ? std::make_unique<core::SoundPriority>() : nullptr;
    PipeReader reader(bench.pipe());
    const bool good = reader.hears("hello") && reader.asks(R"({"do":"open","driver":"A"})", "opened") &&
                      reader.asks(R"({"do":"listen"})", "listening");
    ++ready;
    CHECK(good);
    uint64_t next = 0;
    bool any = false;
    while (good) {
        const PipeReader::Got got = reader.next(500);
        if (got == PipeReader::Got::Sound) {
            const int64_t way = core::now() - reader.sound.time;
            if (any && reader.sound.first != next) account.gaps += reader.sound.first - next;
            any = true;
            next = reader.sound.first + reader.sound.frames;
            account.frames += reader.sound.frames;
            account.longest = std::max(account.longest, way);
            account.all += static_cast<double>(way);
            ++account.buffers;
            for (const size_t f : {size_t{0}, size_t{reader.sound.frames - 1}}) {
                if (reader.sound.at(f, 1) != fakeSample(1, reader.sound.first + f)) ++account.wrong;
            }
        } else if (got == PipeReader::Got::Text && reader.field("is") == "lost") {
            const auto frames = static_cast<uint64_t>(reader.number("frames"));
            (reader.field("where") == "card" ? account.lostByCard : account.lostByReader) += frames;
            next += frames;
        } else if (stop || got == PipeReader::Got::Ended) {
            break;
        }
    }
}

int seconds() {
    const char* wanted = std::getenv("LOAD_SECONDS");
    return wanted ? std::max(1, std::atoi(wanted)) : 60;
}

// Every processor of this computer works as hard as it can.
class Busy {
public:
    Busy() {
        for (unsigned i = 0; i < count; ++i) {
            threads_.emplace_back([this] {
                volatile double number = 1;
                while (!stop_) {
                    for (int k = 0; k < 10'000; ++k) number = number * 1.0000001 + 0.5;
                }
            });
        }
    }
    ~Busy() {
        stop_ = true;
        for (std::thread& thread : threads_) thread.join();
    }
    const unsigned count = std::max(1u, std::thread::hardware_concurrency());

private:
    std::atomic<bool> stop_{false};
    std::vector<std::thread> threads_;
};

}  // namespace

TEST(long_sound_while_all_processors_are_busy) {
    const TestFolder folder;
    Bench bench;
    bench.options.silenceTime = 2000;
    bench.options.log = std::make_shared<core::Log>(folder.path);
    const auto plan = bench.drivers->add("A");
    plan->frames = 128;  // 2.7 ms
    REQUIRE(bench.start());

    std::atomic<int> ready{0};
    auto busy = std::make_unique<Busy>();

    Account raised;
    Account ordinary;
    std::atomic<bool> silent{false};
    std::thread one([&] { listen(bench, true, ready, silent, raised); });
    std::thread two([&] { listen(bench, false, ready, silent, ordinary); });
    const bool begun = soon([&] { return ready == 2; }, 20'000);

    // The thread of the driver, with the priority that a driver gives itself.
    uint64_t called = 0;
    int64_t latest = 0;
    std::thread driver([&] {
        const core::SoundPriority priority;
        const HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                                    TIMER_ALL_ACCESS);
        const int64_t start = core::now();
        const uint64_t all = static_cast<uint64_t>(seconds()) * 48000 / 128;
        while (called < all) {
            const int64_t due = start + static_cast<int64_t>((called + 1) * 128 * 10'000'000 / 48000);
            const int64_t left = due - core::now();
            if (left > 0) {
                LARGE_INTEGER time;
                time.QuadPart = -left;
                SetWaitableTimer(timer, &time, 0, nullptr, nullptr, FALSE);
                WaitForSingleObject(timer, 100);
            } else {
                latest = std::max(latest, -left);
                plan->tick();
                ++called;
            }
        }
        CloseHandle(timer);
    });
    driver.join();
    Sleep(1000);
    silent = true;
    one.join();
    two.join();
    const unsigned processors = busy->count;
    busy.reset();

    std::printf("    %u processors busy, %llu buffers of 128 frames, the driver itself at most %.1f ms late\n", processors,
                static_cast<unsigned long long>(called), static_cast<double>(latest) / 10'000);
    raised.print("a reader with a thread for sound");
    ordinary.print("a reader with an ordinary thread ");
    CHECK(begun);
    CHECK(raised.frames == called * 128);
    CHECK(raised.lostByCard == 0 && raised.lostByReader == 0 && raised.gaps == 0 && raised.wrong == 0);
    // What an ordinary thread gets is up to Windows. What is lost for it is told, and is only its own.
    CHECK(ordinary.lostByCard == 0 && ordinary.gaps == 0 && ordinary.wrong == 0);
    CHECK(ordinary.frames + ordinary.lostByReader == called * 128);
    const std::string log = bench.options.log->text();
    CHECK(log.find("thread for the sound") != std::string::npos);
    std::printf("    log: %s", log.substr(log.find("thread for the sound") - 4, 80).c_str());
    std::printf("\n");
}

// 64 channels in both directions with buffers of 1.3 ms, while every processor is busy.
TEST(long_play_64_channels_while_all_processors_are_busy) {
    Bench bench;
    bench.options.silenceTime = 2000;
    const auto plan = bench.drivers->add("A");
    plan->setInputs(64, ASIOSTInt32LSB);
    plan->setOutputs(64, ASIOSTInt32LSB);
    plan->frames = 64;
    const auto sample = [](size_t channel, uint64_t number) {
        return static_cast<float>(channel * 4096 + number % 4096 + 1) / 524288.0f;
    };
    uint64_t begun = 0;  // the first frame that was heard
    uint64_t good = 0;
    uint64_t holes = 0;
    uint64_t wrong = 0;
    plan->ear = [&](const Plan::Heard& heard) {
        int32_t value = 0;
        for (size_t f = 0; f < 64; ++f) {
            std::memcpy(&value, heard.bytes[0].data() + f * 4, 4);
            if (begun == 0 && value != 0) begun = heard.first + f;
            if (begun == 0 || heard.first + f < begun + 96) continue;
            size_t same = 0;
            size_t zero = 0;
            for (size_t c = 0; c < 64; ++c) {
                std::memcpy(&value, heard.bytes[c].data() + f * 4, 4);
                const double wanted = static_cast<double>(sample(c, heard.first + f)) * 2147483648.0;
                same += static_cast<double>(value) == wanted ? 1 : 0;
                zero += value == 0 ? 1 : 0;
            }
            ++(same == 64 ? good : zero == 64 ? holes : wrong);
        }
    };
    REQUIRE(bench.start());
    const auto busy = std::make_unique<Busy>();

    std::atomic<bool> end{false};
    std::atomic<int> ready{0};
    Account account;
    uint64_t breaks = 0;
    std::thread player([&] {
        const core::SoundPriority priority;  // like any program for sound
        PipeReader pipe(bench.pipe());
        std::string choice;
        for (int c = 0; c < 64; ++c) choice += (c ? "," : "") + std::to_string(c);
        const bool opened = pipe.hears("hello") &&
                            pipe.asks(R"({"do":"open","driver":"A","outputs":true})", "opened") &&
                            pipe.asks("{\"do\":\"play\",\"every\":480,\"channels\":[" + choice + "]}", "playing");
        CHECK(opened);
        ++ready;
        uint64_t sent = 0;
        std::vector<float> samples;
        while (opened && !end) {
            if (pipe.next(1000) != PipeReader::Got::Position) break;
            if (sent == 0) sent = pipe.position.next + 480;
            if (pipe.position.next > sent) {
                ++breaks;
                sent = pipe.position.next;
            }
            const uint64_t until = pipe.position.next + 64 + 480 + 720;
            if (until <= sent) continue;
            samples.clear();
            for (uint64_t n = sent; n < until; ++n) {
                for (size_t c = 0; c < 64; ++c) samples.push_back(sample(c, n));
            }
            if (!pipe.play(1, 1, sent, 64, samples)) break;
            sent = until;
        }
    });
    CHECK(soon([&] { return ready == 1; }, 20'000));
    std::thread reader([&] { listen(bench, true, ready, end, account); });
    CHECK(soon([&] { return ready == 2; }, 20'000));
    {
        CardClock clock(plan);
        Sleep(static_cast<DWORD>(seconds()) * 1000);
        clock.stop();
        std::printf("    %u processors busy, %llu buffers of 64 frames, the driver itself at most %.1f ms late\n", busy->count,
                    static_cast<unsigned long long>(clock.calls), static_cast<double>(clock.latest) / 10'000);
        std::printf("    the program's answer to a call took %.0f us, at most %.0f us\n",
                    static_cast<double>(plan->all) / 10 / static_cast<double>(clock.calls),
                    static_cast<double>(plan->longest) / 10);
    }
    end = true;
    player.join();
    reader.join();
    std::printf("    played: %.1f s right, %llu frames missing, %llu wrong, late %llu times\n",
                static_cast<double>(good) / 48000, static_cast<unsigned long long>(holes),
                static_cast<unsigned long long>(wrong), static_cast<unsigned long long>(breaks));
    account.print("the reader of 64 inputs");
    CHECK(good > static_cast<uint64_t>(seconds()) * 48000 * 9 / 10);
    CHECK(holes == 0 && wrong == 0 && breaks == 0);
    CHECK(account.lostByCard == 0 && account.lostByReader == 0 && account.gaps == 0 && account.wrong == 0);
    CHECK(plan->noise == 0 && plan->overrun == 0);
}

// A player whose sound comes with a clock of its own, a little faster than the card's. It
// stretches what it plays so that as much as it likes lies between the two.
TEST(long_play_with_two_clocks) {
    Bench bench;
    bench.options.silenceTime = 2000;
    const auto plan = bench.drivers->add("A");
    plan->setOutputs(1, ASIOSTFloat32LSB);
    uint64_t silent = 0;
    uint64_t heard = 0;
    float last = 0;
    float steepest = 0;
    plan->ear = [&](const Plan::Heard& buffer) {
        for (size_t f = 0; f < 256; ++f) {
            float value = 0;
            std::memcpy(&value, buffer.bytes[0].data() + f * 4, 4);
            if (heard == 0 && value == 0) continue;
            ++heard;
            silent += value == 0 ? 1 : 0;
            if (heard > 97) steepest = std::max(steepest, std::fabs(value - last));
            last = value;
        }
    };
    REQUIRE(bench.start());
    PipeReader player(bench.pipe());
    REQUIRE(player.hears("hello") && player.asks(R"({"do":"open","driver":"A","outputs":true})", "opened"));
    REQUIRE(player.asks(R"({"do":"play","channels":[0],"every":480})", "playing"));
    const auto clock = std::make_unique<CardClock>(plan, 0.9997);  // the card: 300 millionths slow
    constexpr double kOwn = 48000 * 1.0002;                        // the player: 200 fast
    constexpr double kLikes = 48000 * 0.02;                        // so much it keeps back
    const int64_t start = core::now();
    double at = 0;  // in its own sound
    double least = kLikes;
    double most = kLikes;
    uint64_t sent = 0;
    uint64_t late = 0;
    std::vector<float> samples;
    while (core::now() - start < seconds() * core::kSecond) {
        REQUIRE(player.hearsPosition());
        const uint64_t next = player.position.next;
        if (sent == 0) {
            sent = next + 480;
            at = static_cast<double>(core::now() - start) / core::kSecond * kOwn - kLikes - 1200;
        }
        if (next > sent) ++late;
        sent = std::max(sent, next);
        const uint64_t until = next + 256 + 480 + 480;
        if (until <= sent) continue;
        // What it has by now, less what was sent before the card needs it.
        const double here = static_cast<double>(core::now() - start) / core::kSecond * kOwn;
        const double back = here - at;
        least = std::min(least, back);
        most = std::max(most, back);
        const double speed = 1 + std::clamp((back - kLikes) / 48000 / 2, -0.003, 0.003);
        samples.clear();
        for (; sent + samples.size() < until; at += speed) {
            samples.push_back(static_cast<float>(0.5 * std::sin(6.283185307179586 * 440 / 48000 * at + 0.1)));
        }
        REQUIRE(player.play(1, 1, sent, 1, samples));
        sent = until;
    }
    std::printf("    %.1f s heard, %llu frames silent, late %llu times, between %.1f and %.1f ms kept back\n",
                static_cast<double>(heard) / 48000, static_cast<unsigned long long>(silent),
                static_cast<unsigned long long>(late), least / 48, most / 48);
    // The sine is never steeper than this: no hole and no jump.
    CHECK(steepest < 0.5f * 6.2832f * 440 / 48000 * 1.01f);
    CHECK(heard > static_cast<uint64_t>(seconds()) * 47'000 && silent == 0 && late == 0);
    CHECK(least > 0);  // it never needed what it did not have yet
}
