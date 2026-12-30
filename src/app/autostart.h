// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// The tick "Start with Windows": one value in the user's Run key.

#pragma once

namespace app::autostart {

// The word on the command line that Windows gives back at the start.
inline constexpr wchar_t kWord[] = L"--tray";

bool isOn();
// False when Windows did not take it.
bool set(bool on);

}  // namespace app::autostart
