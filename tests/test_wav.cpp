// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include <cstring>
#include <vector>

#include "bench.h"
#include "check.h"
#include "core/wav.h"

namespace {
std::vector<uint8_t> readAll(const std::wstring& path) {
    std::vector<uint8_t> bytes(1024 * 1024);
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    DWORD count = 0;
    if (file == INVALID_HANDLE_VALUE || !ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr)) {
        count = 0;
    }
    CloseHandle(file);
    bytes.resize(count);
    return bytes;
}
uint32_t at32(const std::vector<uint8_t>& bytes, size_t at) {
    uint32_t value = 0;
    std::memcpy(&value, bytes.data() + at, 4);
    return value;
}
uint32_t at16(const std::vector<uint8_t>& bytes, size_t at) { return at32(bytes, at) & 0xFFFF; }
}  // namespace

TEST(wav_file) {
    const TestFolder folder;
    const std::wstring path = folder.path + L"\\sound.wav";
    const float samples[6] = {0.0f, 1.0f, -1.0f, 0.5f, 0.25f, -0.25f};
    {
        core::WavFile file;
        REQUIRE(file.create(path, 3, 48000));
        CHECK(file.add(reinterpret_cast<const uint8_t*>(samples), 2));
        CHECK(file.addSilence(5000));
        CHECK(file.frames() == 5002);
        CHECK(file.finish());
    }
    const std::vector<uint8_t> bytes = readAll(path);
    REQUIRE(bytes.size() == 80 + 5002 * 12);
    CHECK(std::memcmp(bytes.data(), "RIFF", 4) == 0 && at32(bytes, 4) == bytes.size() - 8);
    CHECK(std::memcmp(bytes.data() + 8, "WAVEfmt ", 8) == 0 && at32(bytes, 16) == 40);
    CHECK(at16(bytes, 20) == 0xFFFE && at16(bytes, 22) == 3);
    CHECK(at32(bytes, 24) == 48000 && at32(bytes, 28) == 48000 * 12);
    CHECK(at16(bytes, 32) == 12 && at16(bytes, 34) == 32);
    CHECK(at16(bytes, 36) == 22 && at16(bytes, 38) == 32 && at16(bytes, 44) == 3);
    CHECK(std::memcmp(bytes.data() + 60, "fact", 4) == 0 && at32(bytes, 68) == 5002);
    CHECK(std::memcmp(bytes.data() + 72, "data", 4) == 0 && at32(bytes, 76) == 5002 * 12);
    CHECK(std::memcmp(bytes.data() + 80, samples, sizeof samples) == 0);
    CHECK(at32(bytes, bytes.size() - 4) == 0);

    core::WavFile again;
    CHECK(!again.create(path, 3, 48000));  // never written over
    CHECK(GetLastError() == ERROR_FILE_EXISTS);
    CHECK(readAll(path).size() == bytes.size());
}

namespace {

void putWords(std::vector<uint8_t>& bytes, const char* text) { bytes.insert(bytes.end(), text, text + 4); }
void put16(std::vector<uint8_t>& bytes, uint32_t value) {
    bytes.push_back(static_cast<uint8_t>(value));
    bytes.push_back(static_cast<uint8_t>(value >> 8));
}
void put32(std::vector<uint8_t>& bytes, uint32_t value) {
    put16(bytes, value);
    put16(bytes, value >> 16);
}

// A file as other programs write it: a plain head, and something in front of the sound.
std::vector<uint8_t> plain(uint32_t tag, uint32_t bits, uint32_t channels, const std::vector<uint8_t>& sound,
                           uint32_t length) {
    std::vector<uint8_t> bytes;
    putWords(bytes, "RIFF");
    put32(bytes, 0);
    putWords(bytes, "WAVE");
    putWords(bytes, "JUNK");
    put32(bytes, 3);
    put32(bytes, 0);  // three bytes and one that makes the length even
    putWords(bytes, "fmt ");
    put32(bytes, 16);
    put16(bytes, tag);
    put16(bytes, channels);
    put32(bytes, 44100);
    put32(bytes, 44100 * channels * bits / 8);
    put16(bytes, channels * bits / 8);
    put16(bytes, bits);
    putWords(bytes, "data");
    put32(bytes, length);
    bytes.insert(bytes.end(), sound.begin(), sound.end());
    return bytes;
}

std::wstring writeAll(const TestFolder& folder, const wchar_t* name, const std::vector<uint8_t>& bytes) {
    const std::wstring path = folder.path + L"\\" + name;
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD count = 0;
    CHECK(WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) && count == bytes.size());
    CloseHandle(file);
    return path;
}

}  // namespace

TEST(wav_read_again) {
    const TestFolder folder;
    const std::wstring path = folder.path + L"\\sound.wav";
    std::vector<float> samples;
    for (int i = 0; i < 300'000; ++i) samples.push_back(static_cast<float>(i % 1000) / 1000.0f - 0.5f);
    {
        core::WavFile file;
        REQUIRE(file.create(path, 3, 96000));
        CHECK(file.add(reinterpret_cast<const uint8_t*>(samples.data()), 100'000));
    }
    core::WavSource source;
    std::string problem;
    REQUIRE(source.open(path, problem));
    CHECK(source.channels() == 3 && source.rate() == 96000 && source.frames() == 100'000);
    std::vector<float> got(samples.size());
    CHECK(source.read(got.data(), 99'000) == 99'000);
    CHECK(source.read(got.data() + 99'000 * 3, 5000) == 1000);
    CHECK(source.read(got.data(), 1) == 0);
    CHECK(got == samples);
    source.seek(50'000);
    CHECK(source.read(got.data(), 1) == 1 && got[0] == samples[150'000]);
}

TEST(wav_read_what_others_write) {
    const TestFolder folder;
    struct Case {
        uint32_t tag;
        uint32_t bits;
        std::vector<uint8_t> bytes;  // 0.5 and -1.0
    };
    const Case cases[] = {
        {1, 8, {0xC0, 0x00}},
        {1, 16, {0x00, 0x40, 0x00, 0x80}},
        {1, 24, {0x00, 0x00, 0x40, 0x00, 0x00, 0x80}},
        {1, 32, {0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00, 0x80}},
        {3, 32, {0x00, 0x00, 0x00, 0x3F, 0x00, 0x00, 0x80, 0xBF}},
        {3, 64, {0, 0, 0, 0, 0, 0, 0xE0, 0x3F, 0, 0, 0, 0, 0, 0, 0xF0, 0xBF}},
    };
    for (const Case& one : cases) {
        // With the right length, and with those that are left behind by who did not finish it.
        for (const uint32_t length : {static_cast<uint32_t>(one.bytes.size()), 0u, 0xFFFFFFFFu}) {
            core::WavSource source;
            std::string problem;
            REQUIRE(source.open(writeAll(folder, L"a.wav", plain(one.tag, one.bits, 1, one.bytes, length)), problem));
            float samples[3] = {9, 9, 9};
            CHECK(source.channels() == 1 && source.rate() == 44100 && source.frames() == 2);
            CHECK(source.read(samples, 3) == 2 && samples[0] == 0.5f && samples[1] == -1.0f && samples[2] == 9);
        }
    }
}

TEST(wav_read_what_is_none) {
    const TestFolder folder;
    const std::vector<uint8_t> sound(64);
    std::vector<uint8_t> shortened = plain(1, 16, 2, sound, 64);
    shortened.resize(50);
    const std::vector<uint8_t> files[] = {
        {}, {'R', 'I', 'F', 'F'}, std::vector<uint8_t>(5000, 'x'), shortened,
        plain(1, 16, 0, sound, 64), plain(1, 12, 2, sound, 64), plain(2, 4, 2, sound, 64), plain(0, 0x110, 1, sound, 64),
        plain(3, 16, 2, sound, 64), plain(1, 16, 2, {}, 0), plain(1, 16, 2, {1, 2, 3}, 3)};
    for (const std::vector<uint8_t>& bytes : files) {
        core::WavSource source;
        std::string problem;
        CHECK(!source.open(writeAll(folder, L"b.wav", bytes), problem) && !problem.empty());
    }
    core::WavSource source;
    std::string problem;
    CHECK(!source.open(folder.path + L"\\nothing.wav", problem) && !problem.empty());
}
