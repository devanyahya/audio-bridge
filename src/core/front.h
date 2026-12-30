// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// Brings a driver's settings window to the front.
//
// Windows lets only the program the user works with put a window in front of the others.
// The settings window is wanted by that program, but it comes from this one, which may have
// no window at all. Left alone it would open behind everything.

#pragma once

namespace core {

// Call this just before the driver is asked for its window. For three seconds the next
// window that this process opens is brought forward, and a program the driver starts for
// its settings may come forward by itself. Returns at once.
void bringNextWindowForward();

}  // namespace core
