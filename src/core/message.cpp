// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "core/message.h"

#include <algorithm>
#include <cstring>

#include "core/json.h"

namespace core {

namespace {

uint32_t readU32(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
           static_cast<uint32_t>(p[3]) << 24;
}

void putU32(uint8_t* p, uint32_t value) noexcept {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(value >> (8 * i));
}

void putU64(uint8_t* p, uint64_t value) noexcept {
    for (int i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>(value >> (8 * i));
}

bool letterOrDigit(uint8_t c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

std::vector<uint8_t> message(const char (&kind)[5], size_t length) {
    std::vector<uint8_t> bytes(kHeadBytes + length);
    std::memcpy(bytes.data(), kind, 4);
    putU32(bytes.data() + 4, static_cast<uint32_t>(length));
    return bytes;
}

json::Writer answer(std::string_view is, std::string_view id) {
    json::Writer writer;
    writer.text("is", is);
    if (!id.empty()) writer.raw("id", id);
    return writer;
}

}  // namespace

void MessageCutter::clear() { *this = MessageCutter(); }

void MessageCutter::add(const uint8_t* bytes, size_t count) {
    if (broken_) return;
    const auto passed = static_cast<size_t>(std::min<uint64_t>(skip_, count));
    skip_ -= passed;
    if (at_ > 0) {
        bytes_.erase(bytes_.begin(), bytes_.begin() + static_cast<std::ptrdiff_t>(at_));
        at_ = 0;
    }
    bytes_.insert(bytes_.end(), bytes + passed, bytes + count);
}

MessageCutter::Got MessageCutter::next(std::string& text) {
    for (;;) {
        if (broken_) return Got::Broken;
        const size_t ready = bytes_.size() - at_;
        if (ready < kHeadBytes) return Got::Nothing;
        const uint8_t* head = bytes_.data() + at_;
        const uint32_t length = readU32(head + 4);
        const bool isText = std::memcmp(head, "TEXT", 4) == 0;
        if (!std::all_of(head, head + 4, letterOrDigit) || length > (isText ? kMostText : kMostSound)) {
            broken_ = true;
            continue;
        }
        if (!isText) {
            const size_t here = std::min<size_t>(length, ready - kHeadBytes);
            at_ += kHeadBytes + here;
            skip_ = length - here;
            continue;
        }
        if (ready - kHeadBytes < length) return Got::Nothing;
        text.assign(reinterpret_cast<const char*>(head + kHeadBytes), length);
        at_ += kHeadBytes + length;
        return Got::Text;
    }
}

bool parseCommand(std::string_view text, Command& command) {
    command = Command();
    json::Value root;
    if (!json::parse(text, root) || !root.is(json::Value::Type::Object)) return false;

    const auto bad = [&command](const char* problem) {
        command.what = Command::Do::Bad;
        command.problem = problem;
        return true;
    };

    if (const json::Value* id = root.find("id")) {
        const bool simple = id->is(json::Value::Type::String) || id->is(json::Value::Type::Number);
        if (!simple || id->raw.size() > kMostIdBytes) {
            return bad("\"id\" must be a string or a number of at most 256 bytes.");
        }
        command.id = id->raw;
    }

    const json::Value* what = root.find("do");
    if (!what || !what->is(json::Value::Type::String)) return bad("\"do\" is missing or is no string.");

    if (what->string == "list") {
        command.what = Command::Do::List;
    } else if (what->string == "open") {
        const json::Value* driver = root.find("driver");
        if (!driver || !driver->is(json::Value::Type::String)) {
            return bad("\"open\" needs \"driver\", a string.");
        }
        command.driver = driver->string;
        command.what = Command::Do::Open;
    } else if (what->string == "listen") {
        const json::Value* channels = root.find("channels");
        if (!channels) {
            command.all = true;
        } else {
            if (!channels->is(json::Value::Type::Array)) return bad("\"channels\" must be a list of numbers.");
            if (channels->items.size() > kMostInputs) return bad("There are too many channels in the list.");
            std::vector<bool> seen(kMostInputs);
            for (const json::Value& item : channels->items) {
                uint64_t channel = 0;
                if (!item.whole(kMostInputs - 1, channel)) {
                    return bad("A channel is a whole number, and the first one is 0.");
                }
                if (seen[static_cast<size_t>(channel)]) return bad("A channel is in the list twice.");
                seen[static_cast<size_t>(channel)] = true;
                command.channels.push_back(static_cast<uint32_t>(channel));
            }
        }
        command.what = Command::Do::Listen;
    } else if (what->string == "panel") {
        command.what = Command::Do::Panel;
    } else if (what->string == "reopen") {
        command.what = Command::Do::Reopen;
    } else if (what->string == "close") {
        command.what = Command::Do::Close;
    } else if (what->string == "status") {
        command.what = Command::Do::Status;
    } else {
        return bad("This command is not known.");
    }
    return true;
}

std::string sayHello(std::string_view program, std::string_view version) {
    return answer("hello", {}).whole("format", 1).text("program", program).text("version", version).done();
}

std::string sayList(std::string_view id, const std::vector<std::string>& drivers) {
    // More names than a TEXT can hold are left out: no computer has them.
    constexpr size_t kRoom = kMostText - 1024;
    std::string names = "[";
    for (const std::string& driver : drivers) {
        const std::string name = json::quoted(driver);
        if (names.size() + name.size() + 1 > kRoom) break;
        if (names.size() > 1) names += ',';
        names += name;
    }
    names += ']';
    return answer("list", id).raw("drivers", names).done();
}

std::string sayOpened(std::string_view id, const DriverInfo& info, uint32_t stream) {
    std::string channels = "[";
    for (const Channel& channel : info.channels) {
        if (channels.size() > 1) channels += ',';
        channels += json::Writer().text("name", channel.name).done();
    }
    channels += ']';
    return answer("opened", id)
        .text("driver", info.driver)
        .whole("stream", stream)
        .real("rate", info.rate)
        .whole("buffer", info.frames)
        .whole("latency", info.latency)
        .raw("channels", channels)
        .done();
}

std::string sayClosed(std::string_view id, std::string_view driver, std::string_view why) {
    return answer("closed", id).text("driver", driver).text("why", why).done();
}

std::string sayListening(std::string_view id, uint32_t set, const std::vector<uint32_t>& channels) {
    std::string list = "[";
    for (const uint32_t channel : channels) {
        if (list.size() > 1) list += ',';
        list += std::to_string(channel);
    }
    list += ']';
    return answer("listening", id).whole("set", set).raw("channels", list).done();
}

std::string sayPanel(std::string_view id) { return answer("panel", id).done(); }

std::string sayLeft(std::string_view id) { return answer("left", id).done(); }

std::string sayLost(std::string_view where, uint64_t frames) {
    return answer("lost", {}).text("where", where).whole("frames", frames).done();
}

std::string sayError(std::string_view id, std::string_view code, std::string_view text,
                     std::string_view otherDriver) {
    json::Writer writer = answer("error", id);
    writer.text("code", code).text("text", text);
    if (!otherDriver.empty()) writer.text("driver", otherDriver);
    return writer.done();
}

std::vector<uint8_t> textMessage(std::string_view json) {
    std::vector<uint8_t> bytes = message("TEXT", json.size());
    std::memcpy(bytes.data() + kHeadBytes, json.data(), json.size());
    return bytes;
}

std::vector<uint8_t> soundMessage(const SoundHead& head) {
    std::vector<uint8_t> bytes =
        message("SND1", kSoundHeadBytes + static_cast<size_t>(head.frames) * head.channels * sizeof(float));
    uint8_t* p = bytes.data() + kHeadBytes;
    putU32(p, head.stream);
    putU32(p + 4, head.frames);
    putU32(p + 8, head.channels);
    putU32(p + 12, head.set);
    putU64(p + 16, head.first);
    putU64(p + 24, static_cast<uint64_t>(head.time));
    return bytes;
}

}  // namespace core
