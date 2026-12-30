// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// The whole core as readers see it, with fake drivers behind it.

#include <windows.h>
#include <aclapi.h>
#include <sddl.h>

#include <memory>
#include <string>
#include <vector>

#include "bench.h"
#include "check.h"
#include "core/clock.h"
#include "core/log.h"
#include "pipe_reader.h"

namespace {

const char* const kOpenA = R"({"do":"open","driver":"A"})";
const char* const kOpenB = R"({"do":"open","driver":"B"})";
const char* const kStatus = R"({"do":"status"})";

// One buffer of the last sound is what the card gave from `first` on.
bool rightSound(const PipeReader::Sound& sound, const std::vector<size_t>& channels, uint64_t cardFirst) {
    if (sound.channels != channels.size()) return false;
    for (size_t f = 0; f < sound.frames; ++f) {
        for (size_t c = 0; c < channels.size(); ++c) {
            if (sound.at(f, c) != fakeSample(channels[c], cardFirst + f)) return false;
        }
    }
    return true;
}

// Connected, greeted, and with the driver open.
void join(PipeReader& reader, const Bench& bench, const char* open = kOpenA) {
    REQUIRE(reader.connect(bench.pipe()));
    REQUIRE(reader.hears("hello"));
    REQUIRE(reader.asks(open, "opened"));
}

}  // namespace

TEST(server_greets_lists_and_tells_how_things_stand) {
    Bench bench;
    bench.drivers->add("A");
    bench.drivers->add("B \xC3\xA9 \"x\"");
    REQUIRE(bench.start());
    PipeReader reader(bench.pipe());
    REQUIRE(reader.hears("hello"));
    CHECK(reader.number("format") == 1);
    CHECK(reader.field("program") == "Test" && reader.field("version") == "1.2.3");
    REQUIRE(reader.asks(R"({"do":"list","id":17})", "list"));
    CHECK(reader.number("id") == 17);
    const core::json::Value* drivers = reader.text.find("drivers");
    REQUIRE(drivers && drivers->items.size() == 2);
    CHECK(drivers->items[0].string == "A" && drivers->items[1].string == "B \xC3\xA9 \"x\"");
    CHECK(bench.drivers->plans["A"]->created == 0);  // nothing was loaded for it
    REQUIRE(reader.asks(kStatus, "closed"));
    CHECK(reader.field("driver").empty() && reader.field("why") == "left");
}

TEST(server_opens_and_hands_on_sound) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    plan->setInputs(4, ASIOSTInt24LSB);
    REQUIRE(bench.start());
    PipeReader reader(bench.pipe());
    REQUIRE(reader.hears("hello"));
    REQUIRE(reader.asks(R"({"do":"open","driver":"A","id":"o"})", "opened"));
    CHECK(reader.field("id") == "o" && reader.field("driver") == "A");
    CHECK(reader.number("stream") == 1 && reader.number("rate") == 48000);
    CHECK(reader.number("buffer") == 256 && reader.number("latency") == 300);
    REQUIRE(reader.count("channels") == 4);
    CHECK(reader.text.find("channels")->items[3].find("name")->string == "Fake 4");

    CHECK(plan->tick(3));
    CHECK(reader.silent(100));  // nobody has listened yet

    REQUIRE(reader.asks(R"({"do":"listen","channels":[2,0]})", "listening"));
    CHECK(reader.number("set") == 1 && reader.count("channels") == 2);
    const int64_t before = core::now();
    CHECK(plan->tick());
    REQUIRE(reader.hearsSound());
    CHECK(reader.sound.stream == 1 && reader.sound.set == 1 && reader.sound.frames == 256);
    CHECK(reader.sound.first == 3 * 256);  // counted since it was opened, heard or not
    CHECK(reader.sound.time >= before && reader.sound.time <= core::now());
    CHECK(rightSound(reader.sound, {2, 0}, 3 * 256));

    REQUIRE(reader.asks(R"({"do":"listen"})", "listening"));
    CHECK(reader.number("set") == 2 && reader.count("channels") == 4);
    CHECK(plan->tick(2));
    REQUIRE(reader.hearsSound());
    CHECK(reader.sound.set == 2 && rightSound(reader.sound, {0, 1, 2, 3}, 4 * 256));
    REQUIRE(reader.hearsSound());
    CHECK(reader.sound.first == 5 * 256);

    REQUIRE(reader.asks(R"({"do":"listen","channels":[]})", "listening"));
    CHECK(reader.number("set") == 3 && reader.count("channels") == 0);
    CHECK(plan->tick(3));
    CHECK(reader.silent(100));
    CHECK(plan->created == 1);
}

TEST(server_every_rate_and_buffer) {
    for (const double rate : {44100.0, 48000.0, 96000.0}) {
        for (const ASIOInt32 frames : {32, 4096}) {
            for (const bool timeInfo : {true, false}) {
                Bench bench;
                const auto plan = bench.drivers->add("A");
                plan->setInputs(32, ASIOSTInt32LSB);
                plan->rate = rate;
                plan->frames = frames;
                plan->timeInfo = timeInfo;
                REQUIRE(bench.start());
                PipeReader reader;
                join(reader, bench);
                CHECK(reader.number("rate") == rate && reader.number("buffer") == frames);
                CHECK(reader.count("channels") == 32);
                REQUIRE(reader.asks(R"({"do":"listen"})", "listening"));
                std::vector<size_t> all;
                for (size_t c = 0; c < 32; ++c) all.push_back(c);
                for (uint64_t i = 0; i < 40; ++i) {
                    CHECK(plan->tick());
                    REQUIRE(reader.hearsSound());
                    const uint64_t first = i * static_cast<uint64_t>(frames);
                    CHECK(reader.sound.first == first && reader.sound.frames == static_cast<uint32_t>(frames));
                    CHECK(rightSound(reader.sound, all, first));
                }
            }
        }
    }
}

TEST(server_unsupported_type_is_silent_and_said) {
    const TestFolder folder;
    Bench bench;
    bench.options.log = std::make_shared<core::Log>(folder.path);
    const auto plan = bench.drivers->add("A");
    plan->types = {ASIOSTFloat32LSB, ASIOSTDSDInt8MSB1};
    REQUIRE(bench.start());
    PipeReader reader;
    join(reader, bench);
    REQUIRE(reader.asks(R"({"do":"listen"})", "listening"));
    CHECK(plan->tick(2));
    REQUIRE(reader.hearsSound());
    REQUIRE(reader.hearsSound());
    CHECK(reader.sound.at(5, 0) == fakeSample(0, 256 + 5));
    for (size_t f = 0; f < 256; ++f) CHECK(reader.sound.at(f, 1) == 0.0f);
    const core::DriverInfo info = bench.status().info;
    REQUIRE(info.channels.size() == 2);
    CHECK(info.channels[0].supported && !info.channels[1].supported);
    CHECK(bench.options.log->text().find("DSDInt8MSB1 (not supported, silent)") != std::string::npos);
}

TEST(server_several_readers_and_other_driver) {
    Bench bench;
    const auto a = bench.drivers->add("A");
    const auto b = bench.drivers->add("B");
    REQUIRE(bench.start());
    PipeReader one;
    PipeReader two;
    join(one, bench);
    join(two, bench);
    CHECK(two.number("stream") == 1);
    CHECK(a->created == 1);

    PipeReader three(bench.pipe());
    REQUIRE(three.hears("hello"));
    REQUIRE(three.asks(kOpenB, "error"));
    CHECK(three.field("code") == "other-driver" && three.field("driver") == "A");
    CHECK(b->created == 0);
    REQUIRE(three.asks(kStatus, "opened"));

    REQUIRE(one.asks(R"({"do":"listen","channels":[0]})", "listening"));
    REQUIRE(two.asks(R"({"do":"listen","channels":[1,0]})", "listening"));
    CHECK(a->tick());
    REQUIRE(one.hearsSound());
    REQUIRE(two.hearsSound());
    CHECK(rightSound(one.sound, {0}, 0) && rightSound(two.sound, {1, 0}, 0));
    CHECK(three.silent(50));  // it has not opened anything
    CHECK(bench.status().readers == 3 && bench.status().using_ == 2);

    // One leaves: the other goes on.
    REQUIRE(one.asks(R"({"do":"close"})", "left"));
    CHECK(a->tick());
    REQUIRE(two.hearsSound());
    CHECK(one.silent(50));
    CHECK(a->alive == 1);

    // The last one leaves: the card is free, and another driver may come.
    REQUIRE(two.asks(R"({"do":"close"})", "left"));
    REQUIRE(two.hears("closed"));
    CHECK(two.field("why") == "left" && two.field("driver") == "A");
    CHECK(soon([&] { return a->alive == 0; }));
    REQUIRE(three.asks(kOpenB, "opened"));
    CHECK(three.number("stream") == 2 && three.field("driver") == "B");
}

TEST(server_open_right_after_the_last_has_left) {
    Bench bench;
    bench.drivers->add("A");
    bench.drivers->add("B");
    REQUIRE(bench.start());
    PipeReader reader;
    join(reader, bench);
    for (int i = 0; i < 10; ++i) {
        // Sent at once, while the driver is still being closed.
        reader.send(R"({"do":"close"})");
        reader.send(i % 2 == 0 ? kOpenB : kOpenA);
        REQUIRE(reader.hears("left"));
        REQUIRE(reader.hears("closed"));
        REQUIRE(reader.hears("opened"));
        CHECK(reader.field("driver") == (i % 2 == 0 ? "B" : "A"));
        CHECK(reader.number("stream") == i + 2);
    }
}

TEST(server_the_window_keeps_a_driver_open) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    bench.drivers->add("B");
    REQUIRE(bench.start());
    bench.server->show("A");
    REQUIRE(soon([&] { return bench.status().shown; }));
    CHECK(bench.status().driver == core::Status::Driver::Open);

    CHECK(plan->tick());
    const auto levels = bench.status().levels;
    REQUIRE(levels && levels->peaks.size() == 2);
    CHECK(soon([&] { return levels->peaks[1] == fakeSample(1, 255); }));

    {
        PipeReader reader;
        join(reader, bench);
        REQUIRE(reader.asks(R"({"do":"close"})", "left"));
        CHECK(reader.silent(100));  // not closed
        CHECK(plan->alive == 1);
        REQUIRE(reader.asks(kOpenB, "error"));
        CHECK(reader.field("code") == "other-driver");
        // The window chooses another one. Nobody else is there.
        bench.server->show("B");
        CHECK(soon([&] { return bench.status().shown && bench.status().name == "B"; }));
        CHECK(plan->alive == 0);
    }
    bench.server->unshow();
    CHECK(soon([&] { return bench.status().driver == core::Status::Driver::Closed; }));
    CHECK(bench.drivers->plans["B"]->alive == 0);

    bench.server->show("nobody");
    CHECK(soon([&] { return bench.status().errorCode == "unknown-driver"; }));
}

TEST(server_a_reader_that_vanishes_leaves) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    REQUIRE(bench.start());
    {
        PipeReader reader;
        join(reader, bench);
        REQUIRE(reader.asks(R"({"do":"listen"})", "listening"));
        CHECK(plan->tick(5));
        // Gone in the middle of the sound and of its own message.
        CHECK(reader.sendBytes("TEXT\x40\0\0\0{\"do\"", 13));
    }
    CHECK(soon([&] { return plan->alive == 0 && bench.status().readers == 0; }));
}

TEST(server_bad_commands_get_an_answer) {
    Bench bench;
    bench.drivers->add("A");
    REQUIRE(bench.start());
    PipeReader reader(bench.pipe());
    REQUIRE(reader.hears("hello"));
    const auto fails = [&](const char* json, const char* code) {
        return reader.asks(json, "error") && reader.field("code") == code && !reader.field("text").empty();
    };
    CHECK(fails(R"({"do":"fly","id":5})", "bad-command") && reader.number("id") == 5);
    CHECK(fails(R"({})", "bad-command"));
    CHECK(fails(R"({"do":"open","driver":"Nobody"})", "unknown-driver"));
    CHECK(fails(R"({"do":"open","driver":""})", "unknown-driver"));
    CHECK(fails(R"({"do":"listen"})", "not-open"));
    CHECK(fails(R"({"do":"panel"})", "not-open"));
    CHECK(fails(R"({"do":"reopen"})", "not-open"));
    CHECK(reader.asks(R"({"do":"close"})", "left"));
    REQUIRE(reader.asks(kOpenA, "opened"));
    CHECK(fails(R"({"do":"listen","channels":[2]})", "bad-command"));
    CHECK(fails(R"({"do":"listen","channels":[0,0]})", "bad-command"));
    REQUIRE(reader.asks(R"({"do":"listen","channels":[1]})", "listening"));
    CHECK(reader.number("set") == 1);  // what failed did not count
    REQUIRE(reader.asks(kOpenA, "opened"));  // once more is no harm
    CHECK(reader.number("stream") == 1);
}

TEST(server_rubbish_ends_one_connection_only) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    REQUIRE(bench.start());
    PipeReader good;
    join(good, bench);
    REQUIRE(good.asks(R"({"do":"listen"})", "listening"));
    const auto text = [](std::string_view body) {
        const auto length = static_cast<uint32_t>(body.size());
        std::string bytes = "TEXT";
        bytes.append(reinterpret_cast<const char*>(&length), 4);
        return bytes + std::string(body);
    };
    const std::vector<std::string> rubbish = {
        std::string(64, '\0'), "GET / HTTP/1.1\r\n\r\n", "TEXT\xFF\xFF\xFF\xFF", text("{"), text("[]"), text(""),
        text("\xFF\xFE"), text(std::string(60'000, '[')), text("{\"do\":\"open\",\"driver\":\"\\ud800\"}")};
    uint64_t next = 0;
    for (const std::string& bytes : rubbish) {
        PipeReader bad;
        join(bad, bench);
        CHECK(bad.sendBytes(bytes.data(), bytes.size()));
        CHECK(bad.ended());
        CHECK(plan->tick());
        REQUIRE(good.hearsSound());
        CHECK(good.sound.first == next);
        next += 256;
    }
    // Kinds nobody knows are no rubbish.
    PipeReader curious;
    join(curious, bench);
    std::string other = "NEW2";
    const uint32_t length = 300'000;
    other.append(reinterpret_cast<const char*>(&length), 4);
    other.append(length, 'x');
    CHECK(curious.sendBytes(other.data(), other.size()));
    CHECK(curious.asks(kStatus, "opened"));
}

TEST(server_a_reader_that_never_reads_holds_up_nobody) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    plan->setInputs(8, ASIOSTFloat32LSB);
    REQUIRE(bench.start());
    PipeReader good;
    PipeReader lazy;
    join(good, bench);
    join(lazy, bench);
    REQUIRE(good.asks(R"({"do":"listen","channels":[0]})", "listening"));
    REQUIRE(lazy.asks(R"({"do":"listen"})", "listening"));
    constexpr uint64_t kBlocks = 600;  // more than three seconds of sound
    for (uint64_t i = 0; i < kBlocks; ++i) {
        CHECK(plan->tick());
        REQUIRE(good.hearsSound());
        CHECK(good.sound.first == i * 256);
    }
    // Now it reads after all. The numbers fit without a gap that is not told.
    uint64_t next = 0;
    uint64_t lost = 0;
    int sounds = 0;
    while (next < kBlocks * 256) {
        const PipeReader::Got got = lazy.next();
        if (got == PipeReader::Got::Text) {
            CHECK(lazy.field("is") == "lost" && lazy.field("where") == "reader");
            lost += static_cast<uint64_t>(lazy.number("frames"));
            next += static_cast<uint64_t>(lazy.number("frames"));
            continue;
        }
        REQUIRE(got == PipeReader::Got::Sound);
        CHECK(lazy.sound.first == next && rightSound(lazy.sound, {0, 1, 2, 3, 4, 5, 6, 7}, next));
        next = lazy.sound.first + 256;
        ++sounds;
    }
    CHECK(next == kBlocks * 256);
    CHECK(lost > 0);
    // Half a second waits for it, and what was on the way and in the pipe already.
    CHECK(sounds >= 93 && sounds <= 93 + 40);

    // Closing waits for nobody either.
    REQUIRE(lazy.asks(kStatus, "opened"));
    for (int i = 0; i < 200; ++i) {
        plan->tick();
        good.hearsSound();
    }
    const ULONGLONG before = GetTickCount64();
    REQUIRE(good.asks(R"({"do":"reopen"})", "closed"));
    REQUIRE(good.hears("opened"));
    CHECK(GetTickCount64() - before < 1000);
}

TEST(server_a_reader_that_asks_without_reading) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    REQUIRE(bench.start());
    PipeReader good;
    join(good, bench);
    REQUIRE(good.asks(R"({"do":"listen"})", "listening"));
    PipeReader noisy(bench.pipe());
    REQUIRE(noisy.hears("hello"));
    std::string flood;
    for (int i = 0; i < 500; ++i) flood += std::string("TEXT\x0d\0\0\0{\"do\":\"list\"}", 21);
    // Until the program takes no more from it.
    int parts = 0;
    while (parts < 1000) {
        OVERLAPPED work{};
        work.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        DWORD written = 0;
        WriteFile(noisy.handle(), flood.data(), static_cast<DWORD>(flood.size()), nullptr, &work);
        const bool taken = WaitForSingleObject(work.hEvent, 300) == WAIT_OBJECT_0;
        if (!taken) CancelIoEx(noisy.handle(), &work);
        GetOverlappedResult(noisy.handle(), &work, &written, TRUE);
        CloseHandle(work.hEvent);
        if (!taken) break;
        ++parts;
    }
    CHECK(parts < 1000);
    for (uint64_t i = 0; i < 50; ++i) {
        CHECK(plan->tick());
        REQUIRE(good.hearsSound(500));
        CHECK(good.sound.first == i * 256);
    }
    CHECK(bench.drivers->listed < 100);  // the registry would have been read as rarely
}

TEST(server_holes_of_the_card) {
    for (const bool timeInfo : {true, false}) {
        Bench bench;
        const auto plan = bench.drivers->add("A");
        plan->timeInfo = timeInfo;
        REQUIRE(bench.start());
        PipeReader reader;
        join(reader, bench);
        REQUIRE(reader.asks(R"({"do":"listen","channels":[0]})", "listening"));
        for (int i = 0; i < 20; ++i) {
            CHECK(plan->tick());
            REQUIRE(reader.hearsSound());
        }
        plan->lose(480);
        CHECK(plan->tick());
        REQUIRE(reader.next() == PipeReader::Got::Text);
        CHECK(reader.field("is") == "lost" && reader.field("where") == "card" && reader.number("frames") == 480);
        REQUIRE(reader.hearsSound());
        CHECK(reader.sound.first == 20 * 256 + 480);
        CHECK(rightSound(reader.sound, {0}, 20 * 256 + 480));

        // A callback that is only late is no hole.
        for (int i = 0; i < 10; ++i) {
            Sleep(60);
            CHECK(plan->tick());
            REQUIRE(reader.hearsSound());
        }
    }
}

TEST(server_overload_without_position) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    plan->positions = false;
    REQUIRE(bench.start());
    PipeReader reader;
    join(reader, bench);
    REQUIRE(reader.asks(R"({"do":"listen"})", "listening"));
    CHECK(plan->say(kAsioSelectorSupported, kAsioOverload) == 1);
    CHECK(plan->tick());
    REQUIRE(reader.hearsSound());
    Sleep(50);
    CHECK(plan->tick());
    REQUIRE(reader.hearsSound());  // late, nothing said: no hole
    CHECK(reader.sound.first == 256);
    CHECK(plan->say(kAsioOverload) == 1);
    Sleep(50);
    CHECK(plan->tick());
    REQUIRE(reader.next() == PipeReader::Got::Text);
    CHECK(reader.field("where") == "card");
    const double missing = reader.number("frames");
    CHECK(missing >= 256 * 7 && missing <= 256 * 40);  // 50 ms and what the computer adds
    REQUIRE(reader.hearsSound());
    CHECK(static_cast<double>(reader.sound.first) == 512 + missing);
}

TEST(server_reset_asked_by_the_driver) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    REQUIRE(bench.start());
    PipeReader reader;
    PipeReader other;
    join(reader, bench);
    join(other, bench);
    REQUIRE(reader.asks(R"({"do":"listen","channels":[1]})", "listening"));
    REQUIRE(reader.asks(R"({"do":"listen","channels":[1,0]})", "listening"));
    CHECK(plan->say(kAsioSelectorSupported, kAsioResetRequest) == 1);
    CHECK(plan->say(kAsioBufferSizeChange, 512) == 0);  // "then ask for a reset"
    {
        const std::lock_guard<std::mutex> guard(plan->lock);
        plan->frames = 512;
    }
    CHECK(plan->say(kAsioResetRequest) == 1);
    for (PipeReader* each : {&reader, &other}) {
        REQUIRE(each->hears("closed"));
        CHECK(each->field("why") == "reset" && each->field("driver") == "A");
        REQUIRE(each->hears("opened"));
        CHECK(each->number("stream") == 2 && each->number("buffer") == 512 && each->number("id") == -1);
    }
    // The choice and its number stay.
    CHECK(plan->tick());
    REQUIRE(reader.hearsSound());
    CHECK(reader.sound.set == 2 && reader.sound.stream == 2 && reader.sound.first == 0);
    CHECK(rightSound(reader.sound, {1, 0}, 0));
    CHECK(plan->created == 2 && plan->alive == 1);
}

TEST(server_a_driver_that_always_asks_for_a_reset) {
    Bench bench;
    bench.options.retryTime = 400;
    const auto plan = bench.drivers->add("A");
    REQUIRE(bench.start());
    PipeReader reader;
    join(reader, bench);
    const ULONGLONG until = GetTickCount64() + 2000;
    while (GetTickCount64() < until) {
        plan->say(kAsioResetRequest);
        Sleep(1);
    }
    CHECK(plan->created > 3 && plan->created <= 12);  // and not hundreds
    CHECK(soon([&] { return bench.status().driver == core::Status::Driver::Open; }));
}

TEST(server_rate_changes) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    REQUIRE(bench.start());
    PipeReader reader;
    join(reader, bench);
    REQUIRE(reader.asks(R"({"do":"listen"})", "listening"));
    plan->sayRate(48000);     // no news
    plan->sayRate(48003.5);   // a clock that is measured
    plan->sayRate(0);         // the clock is lost for a moment
    {
        const std::lock_guard<std::mutex> guard(plan->lock);
        plan->rate = 48000;
    }
    CHECK(reader.silent(150));
    CHECK(plan->created == 1);
    for (const double rate : {96000.0, 44100.0, 48000.0}) {
        plan->sayRate(rate);
        REQUIRE(reader.hears("closed"));
        CHECK(reader.field("why") == "rate");
        REQUIRE(reader.hears("opened"));
        CHECK(reader.number("rate") == rate);
        CHECK(plan->tick());
        REQUIRE(reader.hearsSound());
        CHECK(reader.sound.set == 1);
    }
}

TEST(server_latency_changes_without_closing) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    REQUIRE(bench.start());
    PipeReader reader;
    join(reader, bench);
    {
        const std::lock_guard<std::mutex> guard(plan->lock);
        plan->latency = 777;
    }
    CHECK(plan->say(kAsioLatenciesChanged) == 1);
    CHECK(soon([&] { return bench.status().info.latency == 777; }));
    REQUIRE(reader.asks(kStatus, "opened"));
    CHECK(reader.number("latency") == 777 && reader.number("stream") == 1);
    CHECK(plan->say(kAsioResyncRequest) == 1);
    CHECK(reader.silent(100));
    CHECK(plan->created == 1);
}

TEST(server_a_driver_that_stops_calling_is_gone) {
    Bench bench;
    bench.options.silenceTime = 300;
    const auto plan = bench.drivers->add("A");
    REQUIRE(bench.start());
    PipeReader reader;
    join(reader, bench);
    REQUIRE(reader.asks(R"({"do":"listen","channels":[0]})", "listening"));
    for (int i = 0; i < 10; ++i) {
        CHECK(plan->tick());
        REQUIRE(reader.hearsSound());
        Sleep(50);
    }
    // The cable is pulled: it calls no more, and cannot be opened again for a while.
    plan->startAnswer = ASE_HWMalfunction;
    REQUIRE(reader.hears("closed"));
    CHECK(reader.field("why") == "gone");
    CHECK(soon([&] { return plan->created >= 4; }));  // tried again and again
    REQUIRE(reader.asks(kStatus, "closed"));
    CHECK(reader.field("why") == "gone" && reader.field("driver") == "A");
    REQUIRE(reader.asks(R"({"do":"listen","channels":[1]})", "listening"));  // even now
    plan->startAnswer = ASE_OK;
    REQUIRE(reader.hears("opened"));
    CHECK(plan->tick());
    REQUIRE(reader.hearsSound());
    CHECK(reader.sound.set == 2 && rightSound(reader.sound, {1}, 0));

    // Nobody needs it any more: no more tries.
    plan->startAnswer = ASE_HWMalfunction;
    REQUIRE(reader.hears("closed"));
    reader.leave();
    CHECK(soon([&] { return bench.status().driver == core::Status::Driver::Closed; }));
    const int created = plan->created;
    Sleep(500);
    CHECK(plan->created == created && plan->alive == 0);
}

TEST(server_reopen_that_fails) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    REQUIRE(bench.start());
    PipeReader one;
    PipeReader two;
    join(one, bench);
    join(two, bench);
    plan->startAnswer = ASE_NotPresent;
    REQUIRE(one.asks(R"({"do":"reopen","id":9})", "closed"));
    CHECK(one.field("why") == "reopen");
    REQUIRE(one.hears("error"));
    CHECK(one.field("code") == "in-use" && one.number("id") == 9);
    CHECK(one.field("text") == plan->words);
    REQUIRE(one.hears("closed"));
    CHECK(one.field("why") == "gone");
    REQUIRE(two.hears("closed"));
    REQUIRE(two.hears("closed"));
    CHECK(two.field("why") == "gone");
    plan->startAnswer = ASE_OK;
    REQUIRE(one.hears("opened"));
    REQUIRE(two.hears("opened"));
}

TEST(server_opening_that_fails) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    REQUIRE(bench.start());
    PipeReader reader(bench.pipe());
    REQUIRE(reader.hears("hello"));
    const auto fails = [&](const char* code) {
        return reader.asks(kOpenA, "error") && reader.field("code") == code && !reader.field("text").empty() &&
               soon([&] { return plan->alive == 0; });
    };
    plan->refuseInit = true;
    CHECK(fails("failed") && reader.field("text") == plan->words);
    plan->refuseInit = false;
    plan->buffersAnswer = ASE_NotPresent;
    CHECK(fails("in-use") && reader.field("text") == plan->words);
    plan->buffersAnswer = ASE_OK;
    plan->startAnswer = ASE_HWMalfunction;
    CHECK(fails("in-use"));
    plan->startAnswer = ASE_OK;
    plan->types.clear();
    CHECK(fails("failed"));
    plan->setInputs(513, ASIOSTInt16LSB);
    CHECK(fails("failed"));
    plan->setInputs(2, ASIOSTInt16LSB);
    plan->rate = 0;  // it waits for an external clock and lets nobody set a rate
    CHECK(fails("failed") && reader.field("text").find("no sample rate") != std::string::npos);
    CHECK(plan->wasGiven.empty());
    plan->rate = 48000;
    plan->frames = 0;
    CHECK(fails("failed"));
    plan->frames = 4 * 1024 * 1024;
    CHECK(fails("failed"));
    plan->frames = 256;
    // After its answer nothing is tried again by itself.
    const int created = plan->created;
    CHECK(reader.silent(400));
    CHECK(plan->created == created);
    REQUIRE(reader.asks(kStatus, "closed"));
    REQUIRE(reader.asks(kOpenA, "opened"));
}

TEST(server_a_card_that_names_no_rate) {
    struct Kind {
        bool zero;
        std::vector<double> takes;
        double rate;
    };
    const Kind kinds[] = {
        {false, {44100, 48000, 96000}, 48000}, {true, {44100, 48000}, 48000}, {false, {44100}, 44100},
        {true, {96000}, 0}};  // the last one knows no usual rate
    for (const Kind& kind : kinds) {
        Bench bench;
        const auto plan = bench.drivers->add("A");
        plan->rate = 0;
        plan->zeroIsAnAnswer = kind.zero;
        plan->takes = kind.takes;
        REQUIRE(bench.start());
        PipeReader reader(bench.pipe());
        REQUIRE(reader.hears("hello"));
        if (kind.rate == 0) {
            REQUIRE(reader.asks(kOpenA, "error"));
            CHECK(reader.field("code") == "failed" && plan->wasGiven.empty());
            CHECK(reader.field("text").find("no sample rate") != std::string::npos);
            continue;
        }
        REQUIRE(reader.asks(kOpenA, "opened"));
        CHECK(reader.number("rate") == kind.rate);
        CHECK(plan->wasGiven == std::vector<double>({kind.rate}));
        REQUIRE(reader.asks(R"({"do":"listen"})", "listening"));
        CHECK(plan->tick());
        REQUIRE(reader.hearsSound());
    }
    // One that has a rate keeps it, whatever else it could do.
    Bench bench;
    const auto plan = bench.drivers->add("A");
    plan->rate = 96000;
    plan->takes = {44100, 48000, 96000};
    REQUIRE(bench.start());
    PipeReader reader;
    join(reader, bench);
    CHECK(reader.number("rate") == 96000 && plan->wasGiven.empty());
}

TEST(server_a_driver_that_hangs) {
    for (const Plan::Trouble trouble :
         {Plan::Trouble::CreateHangs, Plan::Trouble::InitHangs, Plan::Trouble::StartHangs}) {
        Bench bench;
        const auto plan = bench.drivers->add("A");
        bench.drivers->add("B");
        plan->trouble = trouble;
        REQUIRE(bench.start());
        PipeReader reader(bench.pipe());
        PipeReader other(bench.pipe());
        REQUIRE(reader.hears("hello") && other.hears("hello"));
        const ULONGLONG before = GetTickCount64();
        reader.send(kOpenA);
        // Everybody else goes on, and so does this one.
        for (int i = 0; i < 5; ++i) {
            CHECK(other.asks(R"({"do":"list"})", "list", 200));
            CHECK(other.asks(kStatus, "closed", 200));
        }
        CHECK(reader.asks(kStatus, "closed", 200));
        REQUIRE(reader.hears("error"));
        const ULONGLONG passed = GetTickCount64() - before;
        CHECK(reader.field("code") == "failed" && passed >= 390 && passed < 1500);

        // It is not loaded a second time while the first still hangs, and says so at once.
        const int created = plan->created;
        const ULONGLONG again = GetTickCount64();
        REQUIRE(reader.asks(kOpenA, "error"));
        CHECK(reader.field("code") == "failed" && GetTickCount64() - again < 200);
        CHECK(plan->created == created);
        // Another driver works meanwhile.
        REQUIRE(other.asks(kOpenB, "opened"));
        CHECK(bench.drivers->plans["B"]->tick());
        REQUIRE(other.asks(R"({"do":"close"})", "left"));
        REQUIRE(other.hears("closed"));

        // The driver comes back after all: it is let go, and can be opened again.
        plan->trouble = Plan::Trouble::None;
        SetEvent(plan->letGo);
        CHECK(soon([&] { return reader.asks(kOpenA, "opened", 1000) || reader.field("code") != "failed"; }));
        CHECK(reader.field("is") == "opened");
        CHECK(plan->tick());
        CHECK(soon([&] { return plan->alive == 1; }));
    }
}

TEST(server_a_driver_that_hangs_while_closing) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    bench.drivers->add("B");
    REQUIRE(bench.start());
    PipeReader reader;
    join(reader, bench);
    plan->trouble = Plan::Trouble::StopHangs;
    REQUIRE(reader.asks(R"({"do":"close"})", "left"));
    REQUIRE(reader.hears("closed"));
    REQUIRE(reader.asks(kStatus, "closed", 200));
    // Another driver has to wait until this one is given up.
    REQUIRE(reader.asks(kOpenB, "opened"));
    REQUIRE(reader.asks(R"({"do":"close"})", "left"));
    REQUIRE(reader.hears("closed"));
    REQUIRE(reader.asks(kOpenA, "error"));
    CHECK(reader.field("code") == "failed");
    // The program ends all the same, and says so.
    bench.server->stop();
    CHECK(bench.server->driverHangs() && bench.server->exitCode() == core::kDriverHung);
}

TEST(server_ends_well) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    REQUIRE(bench.start());
    PipeReader reader;
    PipeReader idle(bench.pipe());
    REQUIRE(idle.hears("hello"));
    join(reader, bench);
    bench.server->stop();
    REQUIRE(reader.hears("closed"));
    CHECK(reader.field("why") == "quit" && reader.field("driver") == "A");
    CHECK(reader.ended() && idle.ended());
    CHECK(plan->alive == 0);
    CHECK(bench.server->exitCode() == core::kEndedWell);
}

TEST(server_settings_window) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    REQUIRE(bench.start());
    PipeReader reader;
    join(reader, bench);
    REQUIRE(reader.asks(R"({"do":"listen"})", "listening"));
    REQUIRE(reader.asks(R"({"do":"panel","id":4})", "panel"));
    CHECK(reader.number("id") == 4);
    plan->panelAnswer = ASE_NotPresent;
    REQUIRE(reader.asks(R"({"do":"panel"})", "error"));
    CHECK(reader.field("code") == "no-panel");

    // One that keeps the driver's thread until it is closed.
    plan->panelAnswer = ASE_OK;
    plan->trouble = Plan::Trouble::PanelStays;
    REQUIRE(reader.asks(R"({"do":"panel"})", "panel"));
    CHECK(plan->tick());
    REQUIRE(reader.hearsSound());
    REQUIRE(reader.asks(R"({"do":"panel"})", "panel", 200));  // open already
    CHECK(plan->panels == 3);
    REQUIRE(reader.asks(R"({"do":"reopen"})", "error"));
    CHECK(reader.field("code") == "failed");
    // What the user sets there makes the driver ask for a reset. That waits for the user.
    CHECK(plan->say(kAsioResetRequest) == 1);
    CHECK(plan->tick());
    REQUIRE(reader.hearsSound());
    CHECK(reader.silent(600));  // longer than a driver may take to answer
    plan->trouble = Plan::Trouble::None;
    SetEvent(plan->letGo);
    REQUIRE(reader.hears("closed"));
    CHECK(reader.field("why") == "reset");
    REQUIRE(reader.hears("opened"));
}

TEST(server_settings_window_comes_to_the_front) {
    // This process has no window and is not the one the user works with, like `serve`.
    if (!GetForegroundWindow()) {
        std::printf("    nobody is at this computer: not tried\n");
        return;
    }
    Bench bench;
    const auto plan = bench.drivers->add("A");
    plan->panelWindow = true;
    REQUIRE(bench.start());
    PipeReader reader;
    join(reader, bench);
    REQUIRE(reader.asks(R"({"do":"panel"})", "panel"));
    const HWND window = plan->panel;
    REQUIRE(window != nullptr);
    CHECK(soon([&] { return GetForegroundWindow() == window; }, 3000));
    REQUIRE(reader.asks(R"({"do":"close"})", "left"));
    CHECK(soon([&] { return !IsWindow(window); }));
}

TEST(server_the_choice_stays_until_the_next_listen) {
    Bench bench;
    bench.options.silenceTime = 300;
    const auto plan = bench.drivers->add("A");
    plan->setInputs(4, ASIOSTFloat32LSB);
    REQUIRE(bench.start());
    PipeReader reader;
    join(reader, bench);
    REQUIRE(reader.asks(R"({"do":"listen","channels":[0]})", "listening"));
    REQUIRE(reader.asks(R"({"do":"listen","channels":[3,1]})", "listening"));
    REQUIRE(reader.number("set") == 2);
    uint32_t stream = 1;
    const auto same = [&] {
        if (!plan->tick() || !reader.hearsSound()) return false;
        const PipeReader::Sound& sound = reader.sound;
        return sound.set == 2 && sound.stream == stream && sound.first == 0 && rightSound(sound, {3, 1}, 0);
    };
    CHECK(same());
    const auto again = [&](const char* why) {
        ++stream;
        return reader.hears("closed") && reader.field("why") == why && reader.hears("opened") && same();
    };
    reader.send(R"({"do":"reopen"})");
    CHECK(again("reopen"));
    plan->say(kAsioResetRequest);
    CHECK(again("reset"));
    plan->sayRate(96000);
    CHECK(again("rate"));
    CHECK(again("gone"));  // it simply calls no more

    // Also when this reader itself closes and opens.
    REQUIRE(reader.asks(R"({"do":"close"})", "left"));
    REQUIRE(reader.hears("closed"));
    ++stream;
    REQUIRE(reader.asks(kOpenA, "opened"));
    CHECK(same());

    // Fewer inputs than before: the shape stays, the input that is gone is silent.
    plan->setInputs(2, ASIOSTFloat32LSB);
    reader.send(R"({"do":"reopen"})");
    REQUIRE(reader.hears("closed"));
    REQUIRE(reader.hears("opened"));
    CHECK(reader.count("channels") == 2);
    CHECK(plan->tick());
    REQUIRE(reader.hearsSound());
    CHECK(reader.sound.set == 2 && reader.sound.channels == 2);
    CHECK(reader.sound.at(9, 0) == 0.0f && reader.sound.at(9, 1) == fakeSample(1, 9));
    REQUIRE(reader.asks(R"({"do":"listen"})", "listening"));
    CHECK(reader.number("set") == 3 && reader.count("channels") == 2);
}

TEST(server_sixteen_readers) {
    Bench bench;
    const auto plan = bench.drivers->add("A");
    REQUIRE(bench.start());
    std::vector<std::unique_ptr<PipeReader>> readers;
    for (int i = 0; i < 16; ++i) {
        readers.push_back(std::make_unique<PipeReader>());
        join(*readers.back(), bench);
        REQUIRE(readers.back()->asks(R"({"do":"listen"})", "listening"));
    }
    PipeReader more;
    CHECK(!more.connect(bench.pipe(), 100) && more.error() == ERROR_PIPE_BUSY);
    for (uint64_t i = 0; i < 20; ++i) {
        CHECK(plan->tick());
        for (const auto& reader : readers) {
            REQUIRE(reader->hearsSound());
            CHECK(reader->sound.first == i * 256);
        }
    }
    CHECK(plan->created == 1);
    readers.erase(readers.begin() + 7);
    CHECK(more.connect(bench.pipe()) && more.hears("hello"));

    for (int i = 0; i < 100; ++i) {  // come and go
        more.leave();
        REQUIRE(more.connect(bench.pipe()));
    }
    CHECK(more.hears("hello"));
}

TEST(server_knows_how_long_it_is_alone) {
    Bench bench;
    REQUIRE(bench.start());
    REQUIRE(soon([&] { return bench.status().aloneSince != 0; }));  // from the start
    CHECK(soon([&] { return bench.status().aloneFor(core::kSecond / 5); }));
    CHECK(!bench.status().aloneFor(60 * core::kSecond));
    {
        PipeReader reader(bench.pipe());
        REQUIRE(reader.hears("hello"));
        CHECK(soon([&] { return bench.status().aloneSince == 0; }));
        Sleep(300);
        CHECK(!bench.status().aloneFor(core::kSecond / 5));
    }
    REQUIRE(soon([&] { return bench.status().aloneSince != 0; }));
    CHECK(!bench.status().aloneFor(core::kSecond / 5));  // counted anew
    CHECK(soon([&] { return bench.status().aloneFor(core::kSecond / 5); }));
}

TEST(server_is_the_only_one_with_its_name) {
    Bench bench;
    REQUIRE(bench.start());
    core::Server second(bench.options);
    CHECK(second.start() == core::Server::Started::NameTaken);
    bench.server->stop();
    CHECK(second.start() == core::Server::Started::Yes);
    PipeReader reader(bench.pipe());
    CHECK(reader.hears("hello"));
}

TEST(server_pipe_is_for_this_user_only) {
    Bench bench;
    REQUIRE(bench.start());
    PipeReader reader(bench.pipe());
    REQUIRE(reader.connected());

    HANDLE token = nullptr;
    REQUIRE(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token));
    alignas(TOKEN_USER) uint8_t room[256] = {};
    DWORD bytes = 0;
    REQUIRE(GetTokenInformation(token, TokenUser, room, sizeof room, &bytes));
    CloseHandle(token);
    const PSID user = reinterpret_cast<const TOKEN_USER*>(room)->User.Sid;

    PSID owner = nullptr;
    PACL who = nullptr;
    PACL label = nullptr;
    PSECURITY_DESCRIPTOR all = nullptr;
    REQUIRE(GetSecurityInfo(reader.handle(), SE_KERNEL_OBJECT,
                            OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION,
                            &owner, nullptr, &who, &label, &all) == ERROR_SUCCESS);
    wchar_t* text = nullptr;
    if (ConvertSecurityDescriptorToStringSecurityDescriptorW(
            all, SDDL_REVISION_1, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION,
            &text, nullptr)) {
        std::printf("    the pipe has %ls\n", text);
        LocalFree(text);
    }

    CHECK(owner && EqualSid(owner, user));

    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    CHECK(GetSecurityDescriptorControl(all, &control, &revision) && (control & SE_DACL_PROTECTED));
    REQUIRE(who && who->AceCount == 1);
    void* entry = nullptr;
    REQUIRE(GetAce(who, 0, &entry));
    const auto* allowed = static_cast<const ACCESS_ALLOWED_ACE*>(entry);
    CHECK(allowed->Header.AceType == ACCESS_ALLOWED_ACE_TYPE && allowed->Header.AceFlags == 0);
    CHECK(EqualSid(const_cast<DWORD*>(&allowed->SidStart), user));

    REQUIRE(label && label->AceCount == 1);
    REQUIRE(GetAce(label, 0, &entry));
    const auto* level = static_cast<const SYSTEM_MANDATORY_LABEL_ACE*>(entry);
    CHECK(level->Header.AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE);
    CHECK(level->Mask == SYSTEM_MANDATORY_LABEL_NO_WRITE_UP);
    CHECK(*GetSidSubAuthority(const_cast<DWORD*>(&level->SidStart), 0) == SECURITY_MANDATORY_MEDIUM_RID);
    LocalFree(all);
}

TEST(server_writes_its_log) {
    const TestFolder folder;
    Bench bench;
    bench.options.log = std::make_shared<core::Log>(folder.path);
    const auto plan = bench.drivers->add("A");
    plan->words = "Look in C:\\Users\\Somebody\\driver.ini";
    REQUIRE(bench.start());
    {
        PipeReader reader;
        join(reader, bench);
        REQUIRE(reader.asks(R"({"do":"listen"})", "listening"));
        for (int i = 0; i < 20; ++i) {
            plan->tick();
            REQUIRE(reader.hearsSound());
        }
        plan->lose(480);
        plan->tick();
        plan->say(kAsioResetRequest);
        REQUIRE(reader.hears("lost"));
        REQUIRE(reader.hears("closed"));
        REQUIRE(reader.hears("opened"));
        plan->startAnswer = ASE_NotPresent;
        REQUIRE(reader.asks(R"({"do":"reopen"})", "closed"));
        REQUIRE(reader.hears("error"));
        Sleep(600);  // some more tries that fail in the same way
    }
    CHECK(soon([&] { return bench.status().readers == 0; }));
    const std::string text = bench.options.log->text();
    const auto count = [&](const char* part) {
        int found = 0;
        for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) ++found;
        return found;
    };
    CHECK(count("Drivers installed: 1.") == 1 && count("    \"A\"\r\n") == 1);
    CHECK(count("Reader 1 has come.") == 1 && count("Reader 1 has left.") == 1);
    CHECK(count("\"A\" is open: 48000 Hz, buffer 256, latency 300, 2 inputs, Float32LSB, stream 1.") == 1);
    CHECK(count("1 hole in the sound of the card, 480 frames.") == 1);
    CHECK(count("\"A\" is being closed: reset.") == 1 && count("\"A\" is being closed: reopen.") == 1);
    CHECK(count("could not be opened, in-use: Look in C:\\Users\\...\\driver.ini") == 1);
    CHECK(text.find("Somebody") == std::string::npos);
    if (check::failures() > 0) std::printf("%s", text.c_str());
}
