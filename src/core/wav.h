// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// Writes sound into a WAV file: 32 bit float, any number of channels, up to 4 GB. And reads
// it from one.

#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/asio_sdk.h"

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

// A WAV file with whole numbers of 8, 16, 24 or 32 bits, or floats of 32 or 64.
class WavSource {
public:
    WavSource() = default;
    ~WavSource() { close(); }
    WavSource(const WavSource&) = delete;
    WavSource& operator=(const WavSource&) = delete;

    // False when it cannot be read, with a sentence for the user in `problem`.
    bool open(const std::wstring& path, std::string& problem);

    uint32_t channels() const { return channels_; }
    uint32_t rate() const { return rate_; }
    uint64_t frames() const { return frames_; }

    // Frame by frame, full scale 1.0. Less than `frames` only at the end of the file.
    size_t read(float* to, size_t frames);
    // The next read() begins at this frame.
    void seek(uint64_t frame) { at_ = frame < frames_ ? frame : frames_; }

private:
    bool readAt(uint64_t place, void* to, size_t count);
    bool readFormat(const uint8_t* format, size_t count);
    void close();

    HANDLE file_ = INVALID_HANDLE_VALUE;
    ASIOSampleType type_ = 0;
    bool bytes_ = false;  // 8 bit without a sign, the one kind ASIO does not know
    uint32_t sampleBytes_ = 0;
    uint32_t channels_ = 0;
    uint32_t rate_ = 0;
    uint64_t begin_ = 0;  // where the sound begins in the file
    uint64_t frames_ = 0;
    uint64_t at_ = 0;
    std::vector<uint8_t> room_;
};

}  // namespace core
