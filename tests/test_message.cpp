// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include <cstring>
#include <string>

#include "check.h"
#include "core/json.h"
#include "core/message.h"

using core::Command;
using core::MessageCutter;

namespace {

std::string packed(std::string_view kind, uint32_t length, std::string_view body) {
    std::string bytes(kind);
    bytes.append(reinterpret_cast<const char*>(&length), 4);
    return bytes + std::string(body);
}
std::string packed(std::string_view kind, std::string_view body) {
    return packed(kind, static_cast<uint32_t>(body.size()), body);
}
void add(MessageCutter& cutter, std::string_view bytes) {
    cutter.add(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size());
}

Command read(std::string_view text) {
    Command command;
    CHECK(core::parseCommand(text, command));
    return command;
}

}  // namespace

TEST(message_cut_in_any_way) {
    const std::string all = packed("TEXT", "{\"a\":1}") + packed("ABCD", "something else") + packed("SND1", "") +
                            packed("TEXT", "") + packed("TEXT", "last");
    for (size_t step = 1; step <= all.size(); ++step) {
        MessageCutter cutter;
        std::vector<std::string> texts;
        std::string text;
        for (size_t at = 0; at < all.size(); at += step) {
            add(cutter, std::string_view(all).substr(at, step));
            while (cutter.next(text) == MessageCutter::Got::Text) texts.push_back(text);
        }
        CHECK(texts == std::vector<std::string>({"{\"a\":1}", "", "last"}));
    }
}

TEST(message_large_unknown_kind_is_passed_over) {
    MessageCutter cutter;
    std::string text;
    add(cutter, packed("ZZZZ", 16 * 1024 * 1024, ""));
    CHECK(cutter.next(text) == MessageCutter::Got::Nothing);
    const std::string part(1024 * 1024, 'x');
    for (int i = 0; i < 16; ++i) {
        add(cutter, part);
        CHECK(cutter.next(text) == MessageCutter::Got::Nothing);
    }
    add(cutter, packed("TEXT", "here"));
    CHECK(cutter.next(text) == MessageCutter::Got::Text && text == "here");
}

TEST(message_too_long_or_rubbish) {
    const auto broken = [](const std::string& bytes) {
        MessageCutter cutter;
        std::string text;
        add(cutter, bytes);
        const bool first = cutter.next(text) == MessageCutter::Got::Broken;
        add(cutter, packed("TEXT", "{}"));  // what comes after does not heal it
        return first && cutter.next(text) == MessageCutter::Got::Broken;
    };
    CHECK(broken(packed("TEXT", 64 * 1024 + 1, "")));
    CHECK(broken(packed("TEXT", 0xFFFFFFFF, "")));
    CHECK(broken(packed("SND1", 16 * 1024 * 1024 + 1, "")));
    CHECK(broken(packed("QQQQ", 0xFFFFFFFF, "")));
    CHECK(broken(std::string(8, '\0')));
    CHECK(broken("GET / HTTP/1.1\r\n\r\n"));
    CHECK(broken(packed("TE\xFF" "T", "")));

    MessageCutter cutter;
    std::string text;
    add(cutter, packed("TEXT", std::string(64 * 1024, ' ')));
    CHECK(cutter.next(text) == MessageCutter::Got::Text && text.size() == 64 * 1024);
}

TEST(message_commands) {
    CHECK(read(R"({"do":"list"})").what == Command::Do::List);
    CHECK(read(R"({"do":"panel","more":[1,{}]})").what == Command::Do::Panel);
    CHECK(read(R"({"do":"reopen"})").what == Command::Do::Reopen);
    CHECK(read(R"({"do":"close"})").what == Command::Do::Close);
    CHECK(read(R"({"do":"status"})").what == Command::Do::Status);

    const Command open = read(R"({"id":"x\"1","do":"open","driver":"A \u00e9"})");
    CHECK(open.what == Command::Do::Open);
    CHECK(open.driver == "A \xC3\xA9");
    CHECK(open.id == R"("x\"1")");

    const Command some = read(R"({"do":"listen","channels":[3,0,511],"id":12345678901234567890})");
    CHECK(some.what == Command::Do::Listen && !some.all);
    CHECK(some.channels == std::vector<uint32_t>({3, 0, 511}));
    CHECK(some.id == "12345678901234567890");
    CHECK(read(R"({"do":"listen"})").all);
    const Command none = read(R"({"do":"listen","channels":[]})");
    CHECK(none.what == Command::Do::Listen && !none.all && none.channels.empty());
}

TEST(message_bad_commands) {
    for (const char* text :
         {R"({})", R"({"do":1})", R"({"do":null})", R"({"do":"LIST"})", R"({"do":"fly"})", R"({"do":"open"})",
          R"({"do":"open","driver":5})", R"({"do":"listen","channels":5})", R"({"do":"listen","channels":null})",
          R"({"do":"listen","channels":["0"]})", R"({"do":"listen","channels":[-1]})",
          R"({"do":"listen","channels":[0.5]})", R"({"do":"listen","channels":[512]})",
          R"({"do":"listen","channels":[1e300]})", R"({"do":"listen","channels":[0,1,0]})",
          R"({"do":"list","id":{}})", R"({"do":"list","id":null})"}) {
        const Command command = read(text);
        if (command.what != Command::Do::Bad) std::printf("    taken: %s\n", text);
        CHECK(command.what == Command::Do::Bad && !command.problem.empty());
    }
    std::string many = "0";
    for (int i = 1; i < 600; ++i) many += "," + std::to_string(i);
    CHECK(read("{\"do\":\"listen\",\"channels\":[" + many + "]}").what == Command::Do::Bad);
    CHECK(read("{\"do\":\"list\",\"id\":\"" + std::string(300, 'x') + "\"}").what == Command::Do::Bad);
    CHECK(read(R"({"do":"fly","id":7})").id == "7");
}

TEST(message_no_object_makes_no_sense) {
    Command command;
    for (const char* text : {"", "[]", "5", "\"list\"", "null", "{\"do\":\"list\"", "do list", "{\"do\":\"list\"}{}"}) {
        CHECK(!core::parseCommand(text, command));
    }
}

TEST(message_answers) {
    core::DriverInfo info;
    info.driver = "A \"card\"";
    info.rate = 48000;
    info.frames = 256;
    info.latency = 312;
    info.channels = {{"In 1", 0, true}, {"In 2", 0, true}};
    CHECK(core::sayHello("P", "1.0") == R"({"is":"hello","format":1,"program":"P","version":"1.0"})");
    CHECK(core::sayOpened("5", info, 7) ==
          R"({"is":"opened","id":5,"driver":"A \"card\"","stream":7,"rate":48000,"buffer":256,"latency":312,)"
          R"("channels":[{"name":"In 1"},{"name":"In 2"}]})");
    CHECK(core::sayList({}, {"a", "b"}) == R"({"is":"list","drivers":["a","b"]})");
    CHECK(core::sayListening("\"x\"", 3, {0, 1}) == R"({"is":"listening","id":"x","set":3,"channels":[0,1]})");
    CHECK(core::sayListening({}, 4, {}) == R"({"is":"listening","set":4,"channels":[]})");
    CHECK(core::sayClosed({}, "D", "left") == R"({"is":"closed","driver":"D","why":"left"})");
    CHECK(core::sayLost("card", 480) == R"({"is":"lost","where":"card","frames":480})");
    CHECK(core::sayError({}, "other-driver", "t", "D") ==
          R"({"is":"error","code":"other-driver","text":"t","driver":"D"})");
    CHECK(core::sayLeft({}) == R"({"is":"left"})" && core::sayPanel("1") == R"({"is":"panel","id":1})");
}

TEST(message_the_widest_answers_fit) {
    core::DriverInfo info;
    info.driver = std::string(255 * 3, '\\');
    // 31 characters that take three bytes each: more than any driver can say in its 32 bytes.
    std::string name;
    for (int i = 0; i < 31; ++i) name += "\xEF\xBD\xB1";
    for (size_t i = 0; i < core::kMostInputs; ++i) info.channels.push_back({name, 0, true});
    CHECK(core::sayOpened(std::string(core::kMostIdBytes, '1'), info, 4'000'000'000u).size() <= core::kMostText);

    const std::vector<std::string> many(5000, std::string(255, 'n'));
    const std::string list = core::sayList(std::string(core::kMostIdBytes, '1'), many);
    CHECK(list.size() <= core::kMostText);
    core::json::Value value;
    CHECK(core::json::parse(list, value));
}

TEST(message_sound_layout) {
    core::SoundHead head;
    head.stream = 0x01020304;
    head.frames = 2;
    head.channels = 3;
    head.set = 9;
    head.first = 0x1122334455667788;
    head.time = -2;
    const std::vector<uint8_t> bytes = core::soundMessage(head);
    REQUIRE(bytes.size() == 8 + 32 + 2 * 3 * 4);
    const uint8_t wanted[40] = {'S', 'N', 'D', '1', 56, 0, 0, 0, 4, 3, 2, 1, 2, 0, 0, 0, 3, 0, 0, 0,
                                9, 0, 0, 0, 0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11,
                                0xFE, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    CHECK(std::memcmp(bytes.data(), wanted, sizeof wanted) == 0);
    CHECK(bytes[40] == 0 && bytes.back() == 0);
}
