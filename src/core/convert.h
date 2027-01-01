// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// The sample types of asio.h to 32 bit float and back, full scale 1.0.

#pragma once

#include <cstddef>

#include "core/asio_sdk.h"

namespace core {

// Bytes of one sample, 0 for a type this program neither reads nor writes (DSD and unknown
// ones). For all others zero bytes are silence.
size_t sampleBytes(ASIOSampleType type) noexcept;

// As in asio.h, without the first letters: "Int24LSB". For the log.
const char* sampleTypeName(ASIOSampleType type) noexcept;

// `from` needs no alignment. A type that is not supported becomes silence.
void toFloat(ASIOSampleType type, const void* from, float* to, size_t frames) noexcept;

// Rounded to the nearest step and cut at full scale; what is no number, or infinite, is
// silence. `to` needs no alignment. A type that is not supported is not written at all.
void fromFloat(ASIOSampleType type, const float* from, void* to, size_t frames) noexcept;

}  // namespace core
