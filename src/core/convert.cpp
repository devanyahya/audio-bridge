// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "core/convert.h"

#include <algorithm>
#include <bit>
#include <cstdint>

namespace core {

namespace {

// Every whole number is brought to the top of 32 bits first, so one factor does for all.
constexpr float kFull = 1.0f / 2147483648.0f;

uint32_t little2(const uint8_t* p) noexcept { return static_cast<uint32_t>(p[0] | p[1] << 8); }
uint32_t big2(const uint8_t* p) noexcept { return static_cast<uint32_t>(p[1] | p[0] << 8); }
uint32_t little3(const uint8_t* p) noexcept { return static_cast<uint32_t>(p[0] | p[1] << 8 | p[2] << 16); }
uint32_t big3(const uint8_t* p) noexcept { return static_cast<uint32_t>(p[2] | p[1] << 8 | p[0] << 16); }
uint32_t little4(const uint8_t* p) noexcept { return little2(p) | little2(p + 2) << 16; }
uint32_t big4(const uint8_t* p) noexcept { return big2(p + 2) | big2(p) << 16; }
uint64_t little8(const uint8_t* p) noexcept {
    return little4(p) | static_cast<uint64_t>(little4(p + 4)) << 32;
}
uint64_t big8(const uint8_t* p) noexcept { return big4(p + 4) | static_cast<uint64_t>(big4(p)) << 32; }

float fromTop(uint32_t bits) noexcept { return static_cast<float>(static_cast<int32_t>(bits)) * kFull; }

template <size_t Step, typename Read>
void each(const uint8_t* from, float* to, size_t frames, Read read) noexcept {
    for (size_t i = 0; i < frames; ++i) to[i] = read(from + i * Step);
}

// Sound in the lowest `Bits` of 32. The bits above should repeat the sign; they are
// shifted out, so a driver that leaves them empty is read correctly too.
template <unsigned Bits>
void rightAligned(const uint8_t* from, float* to, size_t frames, bool big) noexcept {
    if (big) {
        each<4>(from, to, frames, [](const uint8_t* p) { return fromTop(big4(p) << (32 - Bits)); });
    } else {
        each<4>(from, to, frames, [](const uint8_t* p) { return fromTop(little4(p) << (32 - Bits)); });
    }
}

}  // namespace

size_t sampleBytes(ASIOSampleType type) noexcept {
    switch (type) {
        case ASIOSTInt16MSB:
        case ASIOSTInt16LSB:
            return 2;
        case ASIOSTInt24MSB:
        case ASIOSTInt24LSB:
            return 3;
        case ASIOSTInt32MSB:
        case ASIOSTInt32LSB:
        case ASIOSTFloat32MSB:
        case ASIOSTFloat32LSB:
        case ASIOSTInt32MSB16:
        case ASIOSTInt32MSB18:
        case ASIOSTInt32MSB20:
        case ASIOSTInt32MSB24:
        case ASIOSTInt32LSB16:
        case ASIOSTInt32LSB18:
        case ASIOSTInt32LSB20:
        case ASIOSTInt32LSB24:
            return 4;
        case ASIOSTFloat64MSB:
        case ASIOSTFloat64LSB:
            return 8;
        default:
            return 0;
    }
}

const char* sampleTypeName(ASIOSampleType type) noexcept {
    switch (type) {
        case ASIOSTInt16MSB: return "Int16MSB";
        case ASIOSTInt24MSB: return "Int24MSB";
        case ASIOSTInt32MSB: return "Int32MSB";
        case ASIOSTFloat32MSB: return "Float32MSB";
        case ASIOSTFloat64MSB: return "Float64MSB";
        case ASIOSTInt32MSB16: return "Int32MSB16";
        case ASIOSTInt32MSB18: return "Int32MSB18";
        case ASIOSTInt32MSB20: return "Int32MSB20";
        case ASIOSTInt32MSB24: return "Int32MSB24";
        case ASIOSTInt16LSB: return "Int16LSB";
        case ASIOSTInt24LSB: return "Int24LSB";
        case ASIOSTInt32LSB: return "Int32LSB";
        case ASIOSTFloat32LSB: return "Float32LSB";
        case ASIOSTFloat64LSB: return "Float64LSB";
        case ASIOSTInt32LSB16: return "Int32LSB16";
        case ASIOSTInt32LSB18: return "Int32LSB18";
        case ASIOSTInt32LSB20: return "Int32LSB20";
        case ASIOSTInt32LSB24: return "Int32LSB24";
        case ASIOSTDSDInt8LSB1: return "DSDInt8LSB1";
        case ASIOSTDSDInt8MSB1: return "DSDInt8MSB1";
        case ASIOSTDSDInt8NER8: return "DSDInt8NER8";
        default: return "an unknown type";
    }
}

void toFloat(ASIOSampleType type, const void* source, float* to, size_t frames) noexcept {
    const auto* from = static_cast<const uint8_t*>(source);
    switch (type) {
        case ASIOSTInt16LSB:
            each<2>(from, to, frames, [](const uint8_t* p) { return fromTop(little2(p) << 16); });
            break;
        case ASIOSTInt16MSB:
            each<2>(from, to, frames, [](const uint8_t* p) { return fromTop(big2(p) << 16); });
            break;
        case ASIOSTInt24LSB:
            each<3>(from, to, frames, [](const uint8_t* p) { return fromTop(little3(p) << 8); });
            break;
        case ASIOSTInt24MSB:
            each<3>(from, to, frames, [](const uint8_t* p) { return fromTop(big3(p) << 8); });
            break;
        case ASIOSTInt32LSB:
            each<4>(from, to, frames, [](const uint8_t* p) { return fromTop(little4(p)); });
            break;
        case ASIOSTInt32MSB:
            each<4>(from, to, frames, [](const uint8_t* p) { return fromTop(big4(p)); });
            break;
        case ASIOSTFloat32LSB:
            each<4>(from, to, frames, [](const uint8_t* p) { return std::bit_cast<float>(little4(p)); });
            break;
        case ASIOSTFloat32MSB:
            each<4>(from, to, frames, [](const uint8_t* p) { return std::bit_cast<float>(big4(p)); });
            break;
        case ASIOSTFloat64LSB:
            each<8>(from, to, frames,
                    [](const uint8_t* p) { return static_cast<float>(std::bit_cast<double>(little8(p))); });
            break;
        case ASIOSTFloat64MSB:
            each<8>(from, to, frames,
                    [](const uint8_t* p) { return static_cast<float>(std::bit_cast<double>(big8(p))); });
            break;
        case ASIOSTInt32LSB16: rightAligned<16>(from, to, frames, false); break;
        case ASIOSTInt32LSB18: rightAligned<18>(from, to, frames, false); break;
        case ASIOSTInt32LSB20: rightAligned<20>(from, to, frames, false); break;
        case ASIOSTInt32LSB24: rightAligned<24>(from, to, frames, false); break;
        case ASIOSTInt32MSB16: rightAligned<16>(from, to, frames, true); break;
        case ASIOSTInt32MSB18: rightAligned<18>(from, to, frames, true); break;
        case ASIOSTInt32MSB20: rightAligned<20>(from, to, frames, true); break;
        case ASIOSTInt32MSB24: rightAligned<24>(from, to, frames, true); break;
        default:
            std::fill_n(to, frames, 0.0f);
            break;
    }
}

}  // namespace core
