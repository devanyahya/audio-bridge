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

uint64_t readU64(const uint8_t* p) noexcept { return readU32(p) | static_cast<uint64_t>(readU32(p + 4)) << 32; }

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
    pass();
    const auto passed = static_cast<size_t>(std::min<uint64_t>(skip_, count));
    skip_ -= passed;
    if (at_ > 0) {
        bytes_.erase(bytes_.begin(), bytes_.begin() + static_cast<std::ptrdiff_t>(at_));
        at_ = 0;
    }
    bytes_.insert(bytes_.end(), bytes + passed, bytes + count);
}

// The last piece has been looked at.
void MessageCutter::pass() {
    at_ += piece_.frames * piece_.head.channels * sizeof(float);
    piece_.at += static_cast<uint32_t>(piece_.frames);
    piece_.frames = 0;
}

// The head of an OUT1 is here. False when it makes no sense.
bool MessageCutter::beginSound(const uint8_t* head, uint32_t length) {
    piece_ = Piece();
    piece_.head.stream = readU32(head);
    piece_.head.frames = readU32(head + 4);
    piece_.head.channels = readU32(head + 8);
    piece_.head.set = readU32(head + 12);
    piece_.head.first = readU64(head + 16);
    soundLeft_ = length - kPlayHeadBytes;
    // No card has more, so a frame is never long. The product of two such numbers fits.
    return piece_.head.channels <= kMostOutputs &&
           uint64_t{piece_.head.frames} * piece_.head.channels * sizeof(float) == soundLeft_;
}

MessageCutter::Got MessageCutter::next(std::string& text) {
    pass();
    for (;;) {
        if (broken_) return Got::Broken;
        const size_t ready = bytes_.size() - at_;
        if (soundLeft_ > 0) {
            const size_t frameBytes = piece_.head.channels * sizeof(float);
            const size_t frames = static_cast<size_t>(std::min<uint64_t>(ready, soundLeft_)) / frameBytes;
            if (frames == 0) return Got::Nothing;
            soundLeft_ -= frames * frameBytes;
            piece_.samples = bytes_.data() + at_;
            piece_.frames = frames;
            return Got::Sound;
        }
        if (ready < kHeadBytes) return Got::Nothing;
        const uint8_t* head = bytes_.data() + at_;
        const uint32_t length = readU32(head + 4);
        const bool isText = std::memcmp(head, "TEXT", 4) == 0;
        if (!std::all_of(head, head + 4, letterOrDigit) || length > (isText ? kMostText : kMostSound)) {
            broken_ = true;
            continue;
        }
        if (std::memcmp(head, "OUT1", 4) == 0) {
            if (length >= kPlayHeadBytes && ready < kHeadBytes + kPlayHeadBytes) return Got::Nothing;
            if (length < kPlayHeadBytes || !beginSound(head + kHeadBytes, length)) {
                broken_ = true;
                continue;
            }
            at_ += kHeadBytes + kPlayHeadBytes;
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

namespace {

// A list of channels, each from 0 to `most` - 1 and only once. Null when it is good, else
// what is wrong with it.
const char* readChannels(const json::Value& list, size_t most, std::vector<uint32_t>& channels) {
    if (!list.is(json::Value::Type::Array)) return "\"channels\" must be a list of numbers.";
    if (list.items.size() > most) return "There are too many channels in the list.";
    std::vector<bool> seen(most);
    for (const json::Value& item : list.items) {
        uint64_t channel = 0;
        if (!item.whole(most - 1, channel)) return "A channel is a whole number, and the first one is 0.";
        if (seen[static_cast<size_t>(channel)]) return "A channel is in the list twice.";
        seen[static_cast<size_t>(channel)] = true;
        channels.push_back(static_cast<uint32_t>(channel));
    }
    return nullptr;
}

}  // namespace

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
        if (const json::Value* outputs = root.find("outputs")) {
            if (!outputs->is(json::Value::Type::Boolean)) return bad("\"outputs\" must be true or false.");
            command.outputs = outputs->boolean;
        }
        command.driver = driver->string;
        command.what = Command::Do::Open;
    } else if (what->string == "listen") {
        const json::Value* channels = root.find("channels");
        if (!channels) {
            command.all = true;
        } else if (const char* problem = readChannels(*channels, kMostInputs, command.channels)) {
            return bad(problem);
        }
        command.what = Command::Do::Listen;
    } else if (what->string == "play") {
        // Nobody plays on all outputs by mistake: here the list must be there.
        const json::Value* channels = root.find("channels");
        if (!channels) return bad("\"play\" needs \"channels\", a list of numbers.");
        if (const char* problem = readChannels(*channels, kMostOutputs, command.channels)) return bad(problem);
        if (const json::Value* every = root.find("every")) {
            uint64_t frames = 0;
            if (!every->whole(0xFFFFFFFF, frames)) return bad("\"every\" must be a whole number of frames.");
            command.every = static_cast<uint32_t>(frames);
        }
        command.what = Command::Do::Play;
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
    return answer("hello", {}).whole("format", 1).text("program", program).text("version", version).raw("plays", "true").done();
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
    const auto list = [](const std::vector<Channel>& channels, bool numbersOnly) {
        std::string names = "[";
        for (size_t i = 0; i < channels.size(); ++i) {
            if (i > 0) names += ',';
            names += json::Writer().text("name", numbersOnly ? std::to_string(i + 1) : channels[i].name).done();
        }
        return names + ']';
    };
    const auto all = [&](bool numbersOnly) {
        json::Writer writer = answer("opened", id);
        writer.text("driver", info.driver)
            .whole("stream", stream)
            .real("rate", info.rate)
            .whole("buffer", info.frames)
            .whole("latency", info.latency)
            .raw("channels", list(info.channels, false))
            .raw("outputs", list(info.outputs, numbersOnly))
            .raw("playable", info.playable ? "true" : "false");
        if (info.playable) writer.whole("outputLatency", info.outputLatency);
        return writer.done();
    };
    std::string text = all(false);
    // The names of very many outputs beside those of very many inputs may be too much for
    // one TEXT. The inputs were there first and keep theirs.
    return text.size() <= kMostText ? text : all(true);
}

std::string sayClosed(std::string_view id, std::string_view driver, std::string_view why) {
    return answer("closed", id).text("driver", driver).text("why", why).done();
}

namespace {
std::string sayChoice(std::string_view is, std::string_view id, uint32_t set, const std::vector<uint32_t>& channels) {
    std::string list = "[";
    for (const uint32_t channel : channels) {
        if (list.size() > 1) list += ',';
        list += std::to_string(channel);
    }
    list += ']';
    return answer(is, id).whole("set", set).raw("channels", list).done();
}
}  // namespace

std::string sayListening(std::string_view id, uint32_t set, const std::vector<uint32_t>& channels) {
    return sayChoice("listening", id, set, channels);
}

std::string sayPlaying(std::string_view id, uint32_t set, const std::vector<uint32_t>& channels) {
    return sayChoice("playing", id, set, channels);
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

std::vector<uint8_t> positionMessage(const Position& position) {
    std::vector<uint8_t> bytes = message("POS1", kPositionBytes);
    uint8_t* p = bytes.data() + kHeadBytes;
    putU32(p, position.stream);
    putU32(p + 4, position.buffer);
    putU64(p + 8, position.next);
    putU64(p + 16, static_cast<uint64_t>(position.time));
    return bytes;
}

std::vector<uint8_t> playMessage(const PlayHead& head) {
    std::vector<uint8_t> bytes =
        message("OUT1", kPlayHeadBytes + static_cast<size_t>(head.frames) * head.channels * sizeof(float));
    uint8_t* p = bytes.data() + kHeadBytes;
    putU32(p, head.stream);
    putU32(p + 4, head.frames);
    putU32(p + 8, head.channels);
    putU32(p + 12, head.set);
    putU64(p + 16, head.first);
    return bytes;
}

}  // namespace core
