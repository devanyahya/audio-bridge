// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "core/wav.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

#include "core/convert.h"
#include "core/text.h"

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

namespace {
uint32_t u16(const uint8_t* p) { return static_cast<uint32_t>(p[0] | p[1] << 8); }
uint32_t u32(const uint8_t* p) { return u16(p) | u16(p + 2) << 16; }
}  // namespace

void WavSource::close() {
    if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
    file_ = INVALID_HANDLE_VALUE;
    frames_ = 0;
    at_ = 0;
}

bool WavSource::readAt(uint64_t place, void* to, size_t count) {
    LARGE_INTEGER where;
    where.QuadPart = static_cast<LONGLONG>(place);
    DWORD got = 0;
    return SetFilePointerEx(file_, where, nullptr, FILE_BEGIN) &&
           ReadFile(file_, to, static_cast<DWORD>(count), &got, nullptr) && got == count;
}

bool WavSource::readFormat(const uint8_t* format, size_t count) {
    uint32_t tag = u16(format);
    channels_ = u16(format + 2);
    rate_ = u32(format + 4);
    const uint32_t frameBytes = u16(format + 12);
    const uint32_t bits = u16(format + 14);
    // WAVE_FORMAT_EXTENSIBLE: the tag stands at the beginning of the id of the sub-format.
    if (tag == 0xFFFE && count >= 40 && std::memcmp(format + 26, kSubFormatTail, sizeof kSubFormatTail) == 0) {
        tag = u16(format + 24);
    }
    if (bits > 64) return false;
    bytes_ = tag == 1 && bits == 8;
    switch (tag << 8 | bits) {
        case 0x108: type_ = ASIOSTLastEntry; break;
        case 0x110: type_ = ASIOSTInt16LSB; break;
        case 0x118: type_ = ASIOSTInt24LSB; break;
        case 0x120: type_ = ASIOSTInt32LSB; break;
        case 0x320: type_ = ASIOSTFloat32LSB; break;
        case 0x340: type_ = ASIOSTFloat64LSB; break;
        default: return false;
    }
    sampleBytes_ = bits / 8;
    return channels_ > 0 && rate_ > 0 && frameBytes == channels_ * sampleBytes_;
}

bool WavSource::open(const std::wstring& path, std::string& problem) {
    close();
    file_ = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file_ == INVALID_HANDLE_VALUE) {
        problem = "The file could not be opened. " + windowsError(GetLastError());
        return false;
    }
    LARGE_INTEGER whole{};
    GetFileSizeEx(file_, &whole);
    const auto size = static_cast<uint64_t>(whole.QuadPart);
    uint8_t head[12] = {};
    if (!readAt(0, head, sizeof head) || std::memcmp(head, "RIFF", 4) != 0 || std::memcmp(head + 8, "WAVE", 4) != 0) {
        problem = "This is no WAV file.";
        return false;
    }
    bool known = false;
    for (uint64_t place = sizeof head; readAt(place, head, 8);) {
        const uint32_t length = u32(head + 4);
        place += 8;
        if (std::memcmp(head, "fmt ", 4) == 0 && length >= 16) {
            uint8_t format[40] = {};
            const size_t count = std::min<size_t>(length, sizeof format);
            known = readAt(place, format, count) && readFormat(format, count);
            if (!known) break;
        }
        if (std::memcmp(head, "data", 4) == 0 && known) {
            // Who writes a file without knowing its end leaves 0 or the largest number here.
            const uint64_t here = size - std::min(size, place);
            const uint64_t bytes = length == 0 ? here : std::min<uint64_t>(length, here);
            begin_ = place;
            frames_ = bytes / (uint64_t{channels_} * sampleBytes_);
            if (frames_ > 0) return true;
            problem = "There is no sound in this file.";
            return false;
        }
        place += uint64_t{length} + (length & 1);
    }
    problem = known ? "There is no sound in this file."
                    : "This program does not know the kind of sound in this file. It reads whole numbers of 8, 16, 24 "
                      "and 32 bits, and floats.";
    return false;
}

size_t WavSource::read(float* to, size_t frames) {
    const auto count = static_cast<size_t>(std::min<uint64_t>(frames, frames_ - at_));
    const size_t frameBytes = size_t{channels_} * sampleBytes_;
    for (size_t done = 0; done < count;) {
        const size_t part = std::min<size_t>(count - done, 1024 * 1024 / frameBytes + 1);
        room_.resize(part * frameBytes);
        if (!readAt(begin_ + at_ * frameBytes, room_.data(), room_.size())) return done;
        const size_t samples = part * channels_;
        float* here = to + done * channels_;
        if (bytes_) {
            for (size_t i = 0; i < samples; ++i) here[i] = static_cast<float>(room_[i] - 128) / 128.0f;
        } else {
            toFloat(type_, room_.data(), here, samples);
        }
        done += part;
        at_ += part;
    }
    return count;
}

}  // namespace core
