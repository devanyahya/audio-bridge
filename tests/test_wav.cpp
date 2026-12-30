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
