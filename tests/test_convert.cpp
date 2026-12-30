// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "check.h"
#include "core/convert.h"

namespace {

using Bytes = std::vector<uint8_t>;

float one(ASIOSampleType type, Bytes bytes, bool big) {
    if (big) std::reverse(bytes.begin(), bytes.end());
    // One byte off, so that nothing depends on alignment.
    Bytes room(1);
    room.insert(room.end(), bytes.begin(), bytes.end());
    float result = 99;
    core::toFloat(type, room.data() + 1, &result, 1);
    return result;
}

// Bytes of a number, the smallest first.
Bytes little(uint64_t value, size_t count) {
    Bytes bytes;
    for (size_t i = 0; i < count; ++i) bytes.push_back(static_cast<uint8_t>(value >> (8 * i)));
    return bytes;
}

struct Both {
    ASIOSampleType lsb;
    ASIOSampleType msb;
};

// Right aligned or packed: `bits` of sound in `bytes` bytes.
void wholeNumbers(Both type, unsigned bits, size_t bytes) {
    const int64_t full = int64_t{1} << (bits - 1);
    for (const bool big : {false, true}) {
        const ASIOSampleType which = big ? type.msb : type.lsb;
        CHECK(core::sampleBytes(which) == bytes);
        const auto read = [&](int64_t value) { return one(which, little(static_cast<uint64_t>(value), bytes), big); };
        CHECK(read(0) == 0.0f);
        CHECK(read(full - 1) == static_cast<float>(static_cast<double>(full - 1) / static_cast<double>(full)));
        CHECK(read(-full) == -1.0f);
        CHECK(read(1) == static_cast<float>(1.0 / static_cast<double>(full)));
        CHECK(read(-1) == static_cast<float>(-1.0 / static_cast<double>(full)));
        CHECK(read(full / 2) == 0.5f);
        CHECK(read(-full / 4) == -0.25f);
    }
}

}  // namespace

TEST(convert_packed_whole_numbers) {
    wholeNumbers({ASIOSTInt16LSB, ASIOSTInt16MSB}, 16, 2);
    wholeNumbers({ASIOSTInt24LSB, ASIOSTInt24MSB}, 24, 3);
    wholeNumbers({ASIOSTInt32LSB, ASIOSTInt32MSB}, 32, 4);
}

TEST(convert_right_aligned_numbers) {
    wholeNumbers({ASIOSTInt32LSB16, ASIOSTInt32MSB16}, 16, 4);
    wholeNumbers({ASIOSTInt32LSB18, ASIOSTInt32MSB18}, 18, 4);
    wholeNumbers({ASIOSTInt32LSB20, ASIOSTInt32MSB20}, 20, 4);
    wholeNumbers({ASIOSTInt32LSB24, ASIOSTInt32MSB24}, 24, 4);
}

TEST(convert_right_aligned_without_sign_above) {
    // The bits above the sound should repeat its sign. Some drivers leave them empty.
    CHECK(one(ASIOSTInt32LSB24, little(0x00800000, 4), false) == -1.0f);
    CHECK(one(ASIOSTInt32MSB24, little(0x00800000, 4), true) == -1.0f);
    CHECK(one(ASIOSTInt32LSB16, little(0x0000C000, 4), false) == -0.5f);
    CHECK(one(ASIOSTInt32LSB18, little(0x00020000, 4), false) == -1.0f);
    CHECK(one(ASIOSTInt32LSB20, little(0x00080000, 4), false) == -1.0f);
}

TEST(convert_floats_unchanged) {
    for (const float value : {0.0f, 1.0f, -1.0f, 0.1f, -3.75f, 1e-30f, std::numeric_limits<float>::max()}) {
        const Bytes bytes = little(std::bit_cast<uint32_t>(value), 4);
        CHECK(one(ASIOSTFloat32LSB, bytes, false) == value);
        CHECK(one(ASIOSTFloat32MSB, bytes, true) == value);
    }
    CHECK(std::isnan(one(ASIOSTFloat32LSB, little(0x7FC00000, 4), false)));
    for (const double value : {0.0, 1.0, -1.0, 0.5, -0.3333333333333333, 2.5}) {
        const Bytes bytes = little(std::bit_cast<uint64_t>(value), 8);
        CHECK(one(ASIOSTFloat64LSB, bytes, false) == static_cast<float>(value));
        CHECK(one(ASIOSTFloat64MSB, bytes, true) == static_cast<float>(value));
    }
    CHECK(core::sampleBytes(ASIOSTFloat32LSB) == 4);
    CHECK(core::sampleBytes(ASIOSTFloat64MSB) == 8);
}

TEST(convert_byte_order) {
    // Bytes that mean something else the wrong way round.
    const uint8_t bytes[4] = {0x01, 0x02, 0x03, 0x04};
    const auto read = [&](ASIOSampleType type) {
        float result = 0;
        core::toFloat(type, bytes, &result, 1);
        return static_cast<double>(result) * 2147483648.0;
    };
    CHECK(read(ASIOSTInt16LSB) == 0x02010000);
    CHECK(read(ASIOSTInt16MSB) == 0x01020000);
    CHECK(read(ASIOSTInt24LSB) == 0x03020100);
    CHECK(read(ASIOSTInt24MSB) == 0x01020300);
    CHECK(std::abs(read(ASIOSTInt32LSB) - 0x04030201) <= 4);  // a float has 24 bits
    CHECK(std::abs(read(ASIOSTInt32MSB) - 0x01020304) <= 1);
    CHECK(read(ASIOSTInt32LSB24) == 0x03020100);
    CHECK(read(ASIOSTInt32MSB24) == 0x02030400);
}

TEST(convert_not_supported_is_silence) {
    const uint8_t bytes[64] = {0x69, 0x69, 0x69, 0x69};
    for (const ASIOSampleType type : {static_cast<ASIOSampleType>(ASIOSTDSDInt8LSB1),
                                      static_cast<ASIOSampleType>(ASIOSTDSDInt8MSB1),
                                      static_cast<ASIOSampleType>(ASIOSTDSDInt8NER8), ASIOSampleType{5},
                                      ASIOSampleType{-1}, ASIOSampleType{1000}}) {
        float result[4] = {1, 1, 1, 1};
        core::toFloat(type, bytes, result, 4);
        CHECK(core::sampleBytes(type) == 0);
        CHECK(result[0] == 0 && result[1] == 0 && result[2] == 0 && result[3] == 0);
    }
}

TEST(convert_every_type_has_a_name) {
    int known = 0;
    for (ASIOSampleType type = 0; type < ASIOSTLastEntry; ++type) {
        if (std::string(core::sampleTypeName(type)) != "an unknown type") ++known;
        // What can be read has a name.
        CHECK(core::sampleBytes(type) == 0 || std::string(core::sampleTypeName(type)) != "an unknown type");
    }
    CHECK(known == 21);
}
