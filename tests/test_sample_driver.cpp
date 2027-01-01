// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// The sample driver of the ASIO SDK, as a real driver: a COM object in a DLL, with a thread
// of its own that calls. It gives a sine on every first and a saw tooth on every second input.

#include <cmath>
#include <memory>

#include "bench.h"
#include "check.h"
#include "dll_driver.h"
#include "pipe_reader.h"

namespace {

// {188135E1-D565-11D2-854F-00A0C99F5D19}, from asiosmpl.cpp
constexpr CLSID kSample = {0x188135e1, 0xd565, 0x11d2, {0x85, 0x4f, 0x00, 0xa0, 0xc9, 0x9f, 0x5d, 0x19}};

struct SampleBench {
    core::ServerOptions options;
    std::unique_ptr<core::Server> server;

    SampleBench() {
        options.pipe = testPipe();
        options.program = "Test";
        options.version = "1";
        options.source = std::make_shared<DllDriver>("Sample", besideThisProgram(SAMPLE_DRIVER), kSample);
        server = std::make_unique<core::Server>(options);
        REQUIRE(server->start() == core::Server::Started::Yes);
    }
};

// As the driver makes it: 16 bit whole numbers over one buffer of 256.
float sine(uint32_t i) {
    const double value = 0x7fff * std::sin(3.141592654 * 0.2 / 256.0 * i);
    return static_cast<float>(static_cast<int16_t>(value)) / 32768.0f;
}
float saw(uint32_t i) {
    const double value = 0x7fff * (-1.0 + 2.0 / 256.0 * i);
    return static_cast<float>(static_cast<int16_t>(value)) / 32768.0f;
}

}  // namespace

TEST(sample_driver_sound) {
    SampleBench bench;
    PipeReader reader(bench.options.pipe);
    REQUIRE(reader.hears("hello"));
    CHECK(reader.asks(R"({"do":"list"})", "list") && reader.count("drivers") == 1);
    REQUIRE(reader.asks(R"({"do":"open","driver":"Sample"})", "opened"));
    CHECK(reader.field("driver") == "Sample");
    CHECK(reader.number("rate") == 44100);
    CHECK(reader.number("buffer") == 256);
    CHECK(reader.number("latency") == 256);
    CHECK(reader.count("channels") == 16);
    REQUIRE(reader.asks(R"({"do":"listen","channels":[1,0]})", "listening"));

    uint64_t next = 0;
    int64_t time = 0;
    for (int i = 0; i < 100; ++i) {
        REQUIRE(reader.hearsSound());
        const PipeReader::Sound& sound = reader.sound;
        CHECK(sound.frames == 256 && sound.channels == 2 && sound.set == 1);
        CHECK(i == 0 || sound.first == next);
        CHECK(sound.time > time);
        next = sound.first + 256;
        time = sound.time;
        bool same = true;
        for (uint32_t f = 0; f < 256; ++f) {
            same = same && sound.at(f, 0) == saw(f) && sound.at(f, 1) == sine(f);
        }
        CHECK(same);
    }
}

TEST(sample_driver_opens_again_and_again) {
    SampleBench bench;
    PipeReader reader(bench.options.pipe);
    REQUIRE(reader.hears("hello"));
    REQUIRE(reader.asks(R"({"do":"open","driver":"Sample"})", "opened"));
    REQUIRE(reader.asks(R"({"do":"listen"})", "listening"));
    CHECK(reader.count("channels") == 16);
    for (int i = 0; i < 5; ++i) {
        REQUIRE(reader.hearsSound());
        const uint32_t stream = reader.sound.stream;
        REQUIRE(reader.asks(R"({"do":"reopen","id":1})", "closed"));
        CHECK(reader.field("why") == "reopen");
        REQUIRE(reader.hears("opened"));
        CHECK(reader.number("id") == 1);
        CHECK(reader.number("stream") == stream + 1);
        REQUIRE(reader.hearsSound());
        CHECK(reader.sound.stream == stream + 1 && reader.sound.set == 1);
    }
    CHECK(reader.asks(R"({"do":"panel"})", "error") && reader.field("code") == "no-panel");
    CHECK(reader.asks(R"({"do":"close"})", "left"));
    CHECK(reader.hears("closed") && reader.field("why") == "left");
}

// It throws away what it gets for its outputs, but it opens them and calls for them.
TEST(sample_driver_with_outputs) {
    SampleBench bench;
    PipeReader reader(bench.options.pipe);
    PipeReader player(bench.options.pipe);
    REQUIRE(reader.hears("hello") && player.hears("hello"));
    REQUIRE(reader.asks(R"({"do":"open","driver":"Sample"})", "opened"));
    CHECK(reader.count("outputs") == 16 && !reader.text.find("playable")->boolean);
    REQUIRE(reader.asks(R"({"do":"listen","channels":[0]})", "listening"));
    REQUIRE(reader.hearsSound());
    REQUIRE(player.asks(R"({"do":"open","driver":"Sample","outputs":true})", "opened"));
    CHECK(player.number("stream") == 2 && player.text.find("playable")->boolean);
    CHECK(player.number("outputLatency") == 512);
    REQUIRE(player.asks(R"({"do":"play","channels":[15,0]})", "playing"));
    REQUIRE(player.hearsPosition());
    uint64_t next = player.position.next;
    for (int i = 0; i < 50; ++i) {
        CHECK(player.play(2, 1, next, 2, std::vector<float>(512, 0.1f)));
        REQUIRE(player.hearsPosition());
        CHECK(player.position.next >= next + 256 && player.position.stream == 2);
        next = player.position.next;
    }
    REQUIRE(reader.hears("closed"));
    REQUIRE(reader.hears("opened"));
    REQUIRE(reader.hearsSound());
    CHECK(reader.sound.stream == 2 && reader.sound.at(100, 0) == sine(100));
}
