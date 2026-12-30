// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// A minute of sound while every processor is busy. Not run with the others: core_tests long_sound

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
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

}  // namespace

TEST(long_sound_while_all_processors_are_busy) {
    const TestFolder folder;
    Bench bench;
    bench.options.silenceTime = 2000;
    bench.options.log = std::make_shared<core::Log>(folder.path);
    const auto plan = bench.drivers->add("A");
    plan->frames = 128;  // 2.7 ms
    REQUIRE(bench.start());

    std::atomic<bool> stop{false};
    std::atomic<int> ready{0};
    std::vector<std::thread> busy;
    const unsigned processors = std::max(1u, std::thread::hardware_concurrency());
    for (unsigned i = 0; i < processors; ++i) {
        busy.emplace_back([&stop] {
            volatile double number = 1;
            while (!stop) {
                for (int k = 0; k < 10'000; ++k) number = number * 1.0000001 + 0.5;
            }
        });
    }

    Account raised;
    Account ordinary;
    std::atomic<bool> silent{false};
    std::thread one([&] { listen(bench, true, ready, silent, raised); });
    std::thread two([&] { listen(bench, false, ready, silent, ordinary); });
    const bool begun = soon([&] { return ready == 2; }, 20'000);

    // The thread of the driver, with the priority that a driver gives itself.
    const char* wanted = std::getenv("LOAD_SECONDS");
    const int seconds = wanted ? std::max(1, std::atoi(wanted)) : 60;
    uint64_t called = 0;
    int64_t latest = 0;
    std::thread driver([&] {
        const core::SoundPriority priority;
        const HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                                    TIMER_ALL_ACCESS);
        const int64_t start = core::now();
        const uint64_t all = static_cast<uint64_t>(seconds) * 48000 / 128;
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
    stop = true;
    for (std::thread& thread : busy) thread.join();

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
