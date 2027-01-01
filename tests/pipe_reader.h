// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// A reader for the tests. It knows the format from FORMAT.md, waits only so long, and tells
// a test that expects something else than what comes.

#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/json.h"

class PipeReader {
public:
    static constexpr DWORD kPatience = 5000;  // milliseconds

    enum class Got { Text, Sound, Position, Nothing, Ended };

    PipeReader() = default;
    explicit PipeReader(const std::wstring& pipe) { connect(pipe); }
    ~PipeReader() { leave(); }
    PipeReader(const PipeReader&) = delete;
    PipeReader& operator=(const PipeReader&) = delete;

    // Tries until `patience` is over.
    bool connect(const std::wstring& pipe, DWORD patience = kPatience);
    bool connected() const { return pipe_ != INVALID_HANDLE_VALUE; }
    DWORD error() const { return error_; }
    HANDLE handle() const { return pipe_; }
    void leave();

    bool send(std::string_view json);
    bool sendBytes(const void* bytes, size_t count);

    Got next(DWORD patience = kPatience);

    // The last TEXT and the last SND1.
    core::json::Value text;
    std::string raw;
    struct Sound {
        uint32_t stream = 0, frames = 0, channels = 0, set = 0;
        uint64_t first = 0;
        int64_t time = 0;
        std::vector<float> samples;
        float at(size_t frame, size_t channel) const { return samples[frame * channels + channel]; }
    } sound;

    // The last POS1.
    struct Position {
        uint32_t stream = 0, buffer = 0;
        uint64_t next = 0;
        int64_t time = 0;
    } position;

    // An OUT1 with these samples, frame by frame.
    bool play(uint32_t stream, uint32_t set, uint64_t first, uint32_t channels, const std::vector<float>& samples);

    // The next message is a TEXT with this `is`. Sound and positions before it are passed over.
    bool hears(std::string_view is, DWORD patience = kPatience);
    // Sends, and the answer is this one.
    bool asks(std::string_view json, std::string_view is, DWORD patience = kPatience);
    // The next message is sound.
    bool hearsSound(DWORD patience = kPatience);
    // The next message is a position.
    bool hearsPosition(DWORD patience = kPatience);
    // Nothing comes for so long.
    bool silent(DWORD time);
    // The connection ends, whatever comes before.
    bool ended(DWORD patience = kPatience);

    std::string field(std::string_view name) const;
    double number(std::string_view name) const;  // -1 when there is none
    size_t count(std::string_view name) const;    // the length of a list

private:
    bool fill(size_t count, ULONGLONG until);

    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    HANDLE event_ = nullptr;
    DWORD error_ = 0;
    std::vector<uint8_t> bytes_;
    bool ended_ = false;
};
