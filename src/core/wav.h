// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// Writes sound into a WAV file: 32 bit float, any number of channels, up to 4 GB.

#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace core {

class WavFile {
public:
    WavFile() = default;
    ~WavFile() { finish(); }
    WavFile(const WavFile&) = delete;
    WavFile& operator=(const WavFile&) = delete;

    // A file that is there already is not touched: false, and GetLastError says so.
    bool create(const std::wstring& path, uint32_t channels, uint32_t rate);

    // `samples`: frame by frame, little endian floats. False when the disk or the file is full.
    bool add(const uint8_t* samples, uint64_t frames);
    bool addSilence(uint64_t frames);

    // Writes the lengths into the head and closes the file.
    bool finish();

    uint64_t frames() const { return frames_; }
    // No more than this many frames fit into the file.
    uint64_t mostFrames() const;

private:
    bool write(const void* bytes, size_t count);
    bool writeHead();

    HANDLE file_ = INVALID_HANDLE_VALUE;
    uint32_t channels_ = 0;
    uint32_t rate_ = 0;
    uint64_t frames_ = 0;
};

}  // namespace core
