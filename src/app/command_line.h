// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// list, levels, save and play.

#pragma once

#include <string>
#include <vector>

namespace app {

// True for the words this file knows, and for a call for help.
bool isCommand(const std::wstring& word);

// Does what the words say and returns the exit code. `folder` is where the log is.
int runCommand(const std::vector<std::wstring>& words, const std::wstring& folder);

}  // namespace app
