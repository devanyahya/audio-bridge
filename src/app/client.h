// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// A reader of the pipe for the command line, and a player. It simply waits for what comes.

#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/json.h"
#include "core/message.h"

namespace app {

class Client {
public:
    enum class Got { Text, Sound, Position, Ended };

    Client() = default;
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    // False when there is no pipe, or it is not open to this user. See GetLastError.
    bool connect(const std::wstring& pipe);
    bool send(std::string_view json);
    // The samples of the OUT1 lie frame by frame, as many as the head says.
    bool play(const core::PlayHead& head, const float* samples);

    // Waits for the next message. Afterwards text(), position(), or sound() and samples() hold it.
    Got next();

    // Ends the waiting, now and from then on. From any thread.
    void interrupt();
    // The thread that calls next() says so when it no longer does.
    void finished() { finished_.store(true); }
    bool interrupted() const { return interrupted_.load(); }

    const core::json::Value& text() const { return text_; }
    bool textIs(std::string_view is) const;
    std::string field(std::string_view name) const;
    uint64_t number(std::string_view name) const;
    bool isTrue(std::string_view name) const;

    const core::SoundHead& sound() const { return sound_; }
    const uint8_t* samples() const { return body_.data() + core::kSoundHeadBytes; }
    const core::Position& position() const { return position_; }

private:
    bool write(const std::vector<uint8_t>& message);
    bool read(uint8_t* bytes, size_t count);

    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    HANDLE thread_ = nullptr;
    std::atomic<bool> interrupted_{false};
    std::atomic<bool> finished_{false};
    std::vector<uint8_t> body_;
    std::string json_;
    core::json::Value text_;
    core::SoundHead sound_;
    core::Position position_;
};

}  // namespace app
