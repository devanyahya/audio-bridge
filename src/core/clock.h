// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// Windows' performance counter in units of 100 ns, the clock of the format.

#pragma once

#include <windows.h>

#include <cstdint>

namespace core {

inline constexpr int64_t kSecond = 10'000'000;
inline constexpr int64_t kMillisecond = 10'000;

namespace detail {
inline int64_t counterFrequency() noexcept {
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    return frequency.QuadPart > 0 ? frequency.QuadPart : 1;
}
// Read once when the program starts, so that a driver's callback finds it ready.
inline const int64_t kCounterFrequency = counterFrequency();
}  // namespace detail

inline int64_t ticksToTime(int64_t ticks, int64_t frequency) noexcept {
    return ticks / frequency * kSecond + ticks % frequency * kSecond / frequency;
}

inline int64_t now() noexcept {
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    return ticksToTime(counter.QuadPart, detail::kCounterFrequency);
}

}  // namespace core
