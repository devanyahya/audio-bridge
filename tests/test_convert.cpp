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

// The bytes that a sample becomes, in the order of the type, one byte off as well.
Bytes back(ASIOSampleType type, float sample) {
    Bytes room(1 + core::sampleBytes(type) + 1, 0xEE);
    core::fromFloat(type, &sample, room.data() + 1, 1);
    CHECK(room.front() == 0xEE && room.back() == 0xEE);  // nothing beside it
    return Bytes(room.begin() + 1, room.end() - 1);
}

// `bits` of sound in `bytes` bytes, the other way round.
void toWholeNumbers(Both type, unsigned bits, size_t bytes) {
    const int64_t full = int64_t{1} << (bits - 1);
    const double step = 1.0 / static_cast<double>(full);
    const float infinite = std::numeric_limits<float>::infinity();
    for (const bool big : {false, true}) {
        const auto becomes = [&](float sample, int64_t value) {
            Bytes wanted = little(static_cast<uint64_t>(value), bytes);
            if (big) std::reverse(wanted.begin(), wanted.end());
            return back(big ? type.msb : type.lsb, sample) == wanted;
        };
        CHECK(becomes(0.0f, 0) && becomes(-0.0f, 0));
        CHECK(becomes(0.5f, full / 2) && becomes(-0.25f, -full / 4));
        CHECK(becomes(-1.0f, -full));
        // Cut: there is no whole number for +1.0.
        CHECK(becomes(1.0f, full - 1) && becomes(1.5f, full - 1) && becomes(1e30f, full - 1));
        CHECK(becomes(-1.5f, -full) && becomes(-1e30f, -full));
        CHECK(becomes(infinite, 0) && becomes(-infinite, 0) && becomes(std::nanf(""), 0));
        // Rounded to the nearest step, not cut off below it.
        for (const int64_t value : {int64_t{1}, int64_t{2}, int64_t{1000}, int64_t{-1}, int64_t{-1000}}) {
            const auto around = [&](double part) {
                return becomes(static_cast<float>((static_cast<double>(value) + part) * step), value);
            };
            CHECK(around(0) && around(0.4) && around(-0.4));
        }
        CHECK(becomes(static_cast<float>(0.5 * step), 1) && becomes(static_cast<float>(-0.5 * step), -1));
        CHECK(becomes(static_cast<float>(0.49 * step), 0) && becomes(static_cast<float>(-0.49 * step), 0));
    }
}

}  // namespace

TEST(convert_to_whole_numbers) {
    toWholeNumbers({ASIOSTInt16LSB, ASIOSTInt16MSB}, 16, 2);
    toWholeNumbers({ASIOSTInt24LSB, ASIOSTInt24MSB}, 24, 3);
    toWholeNumbers({ASIOSTInt32LSB, ASIOSTInt32MSB}, 32, 4);
    // In 32 bits with the sign repeated above, as the SDK wants it.
    toWholeNumbers({ASIOSTInt32LSB16, ASIOSTInt32MSB16}, 16, 4);
    toWholeNumbers({ASIOSTInt32LSB18, ASIOSTInt32MSB18}, 18, 4);
    toWholeNumbers({ASIOSTInt32LSB20, ASIOSTInt32MSB20}, 20, 4);
    toWholeNumbers({ASIOSTInt32LSB24, ASIOSTInt32MSB24}, 24, 4);
}

TEST(convert_every_16_and_24_bit_number_there_and_back) {
    for (int32_t value = -32768; value <= 32767; ++value) {
        const Bytes bytes = little(static_cast<uint64_t>(value), 2);
        if (back(ASIOSTInt16LSB, one(ASIOSTInt16LSB, bytes, false)) != bytes) {
            CHECK(!"the same number");
            break;
        }
    }
    std::vector<float> samples(1 << 24);
    Bytes bytes(samples.size() * 3);
    for (size_t i = 0; i < samples.size(); ++i) {
        for (size_t b = 0; b < 3; ++b) bytes[i * 3 + b] = static_cast<uint8_t>(i >> (8 * b));
    }
    core::toFloat(ASIOSTInt24LSB, bytes.data(), samples.data(), samples.size());
    Bytes again(bytes.size());
    core::fromFloat(ASIOSTInt24LSB, samples.data(), again.data(), samples.size());
    CHECK(again == bytes);
}

TEST(convert_to_floats) {
    const float infinite = std::numeric_limits<float>::infinity();
    struct Case {
        float from;
        float to;
    };
    for (const Case& c : {Case{0, 0}, Case{1, 1}, Case{-1, -1}, Case{0.1f, 0.1f}, Case{-1e-30f, -1e-30f},
                          Case{1.0001f, 1}, Case{-3, -1}, Case{1e30f, 1}, Case{infinite, 0}, Case{-infinite, 0},
                          Case{std::nanf(""), 0}}) {
        CHECK(back(ASIOSTFloat32LSB, c.from) == little(std::bit_cast<uint32_t>(c.to), 4));
        CHECK(back(ASIOSTFloat64LSB, c.from) == little(std::bit_cast<uint64_t>(static_cast<double>(c.to)), 8));
        CHECK(one(ASIOSTFloat32MSB, back(ASIOSTFloat32MSB, c.from), false) == c.to);
        CHECK(one(ASIOSTFloat64MSB, back(ASIOSTFloat64MSB, c.from), false) == c.to);
    }
    Bytes wanted = little(std::bit_cast<uint32_t>(0.1f), 4);
    std::reverse(wanted.begin(), wanted.end());
    CHECK(back(ASIOSTFloat32MSB, 0.1f) == wanted);
}

TEST(convert_nothing_is_written_for_a_type_not_supported) {
    uint8_t bytes[16];
    std::fill(std::begin(bytes), std::end(bytes), uint8_t{0xEE});
    const float samples[2] = {0.5f, 0.5f};
    core::fromFloat(ASIOSTDSDInt8LSB1, samples, bytes, 2);
    core::fromFloat(ASIOSampleType{-1}, samples, bytes, 2);
    CHECK(std::all_of(std::begin(bytes), std::end(bytes), [](uint8_t b) { return b == 0xEE; }));
}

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
