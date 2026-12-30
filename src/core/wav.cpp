// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "core/wav.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

namespace core {

namespace {

constexpr uint32_t kHeadBytes = 80;

class Head {
public:
    void word(const char (&text)[5]) { put(text, 4); }
    void u16(uint32_t value) {
        const uint8_t bytes[2] = {static_cast<uint8_t>(value), static_cast<uint8_t>(value >> 8)};
        put(bytes, 2);
    }
    void u32(uint32_t value) {
        u16(value & 0xFFFF);
        u16(value >> 16);
    }
    void put(const void* bytes, size_t count) {
        std::memcpy(bytes_.data() + at_, bytes, count);
        at_ += count;
    }
    const uint8_t* data() const { return bytes_.data(); }
    size_t size() const { return at_; }

private:
    std::array<uint8_t, kHeadBytes> bytes_{};
    size_t at_ = 0;
};

// What follows the format tag 3 (IEEE float) in the id of a WAVE_FORMAT_EXTENSIBLE sub-format.
constexpr uint8_t kSubFormatTail[14] = {0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80,
                                        0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};

}  // namespace

bool WavFile::create(const std::wstring& path, uint32_t channels, uint32_t rate) {
    finish();
    file_ = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL,
                        nullptr);
    if (file_ == INVALID_HANDLE_VALUE) return false;
    channels_ = channels;
    rate_ = rate;
    frames_ = 0;
    return writeHead();
}

uint64_t WavFile::mostFrames() const {
    return channels_ == 0 ? 0 : (0xFFFFFFFFull - kHeadBytes) / (uint64_t{channels_} * sizeof(float));
}

bool WavFile::write(const void* bytes, size_t count) {
    const auto* at = static_cast<const uint8_t*>(bytes);
    while (count > 0) {
        const auto part = static_cast<DWORD>(std::min<size_t>(count, 1024 * 1024));
        DWORD written = 0;
        if (!WriteFile(file_, at, part, &written, nullptr) || written != part) return false;
        at += part;
        count -= part;
    }
    return true;
}

bool WavFile::writeHead() {
    const uint32_t frameBytes = channels_ * static_cast<uint32_t>(sizeof(float));
    const auto dataBytes = static_cast<uint32_t>(frames_ * frameBytes);
    Head head;
    head.word("RIFF");
    head.u32(kHeadBytes - 8 + dataBytes);
    head.word("WAVE");
    head.word("fmt ");
    head.u32(40);
    head.u16(0xFFFE);  // WAVE_FORMAT_EXTENSIBLE, for more than two channels
    head.u16(channels_);
    head.u32(rate_);
    head.u32(rate_ * frameBytes);
    head.u16(frameBytes);
    head.u16(32);
    head.u16(22);
    head.u16(32);
    head.u32(0);  // the channels belong to no loudspeaker
    head.u16(3);
    head.put(kSubFormatTail, sizeof kSubFormatTail);
    head.word("fact");
    head.u32(4);
    head.u32(static_cast<uint32_t>(frames_));
    head.word("data");
    head.u32(dataBytes);
    return write(head.data(), head.size());
}

bool WavFile::add(const uint8_t* samples, uint64_t frames) {
    if (file_ == INVALID_HANDLE_VALUE || frames > mostFrames() - frames_) return false;
    if (!write(samples, static_cast<size_t>(frames * channels_ * sizeof(float)))) return false;
    frames_ += frames;
    return true;
}

bool WavFile::addSilence(uint64_t frames) {
    const std::vector<uint8_t> silence(size_t{4096} * channels_ * sizeof(float));
    while (frames > 0) {
        const uint64_t part = std::min<uint64_t>(frames, 4096);
        if (!add(silence.data(), part)) return false;
        frames -= part;
    }
    return true;
}

bool WavFile::finish() {
    if (file_ == INVALID_HANDLE_VALUE) return true;
    const bool good = SetFilePointer(file_, 0, nullptr, FILE_BEGIN) != INVALID_SET_FILE_POINTER && writeHead();
    CloseHandle(file_);
    file_ = INVALID_HANDLE_VALUE;
    return good;
}

}  // namespace core
