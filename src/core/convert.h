// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// The sample types of asio.h to 32 bit float, full scale 1.0.

#pragma once

#include <cstddef>

#include "core/asio_sdk.h"

namespace core {

// Bytes of one sample, 0 for a type this program does not read (DSD and unknown ones).
size_t sampleBytes(ASIOSampleType type) noexcept;

// As in asio.h, without the first letters: "Int24LSB". For the log.
const char* sampleTypeName(ASIOSampleType type) noexcept;

// `from` needs no alignment. A type that is not supported becomes silence.
void toFloat(ASIOSampleType type, const void* from, float* to, size_t frames) noexcept;

}  // namespace core
