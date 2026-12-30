// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// Who may open the pipe: the Windows user this program runs as, and nobody else, with
// administrator rights on either side or without.

#pragma once

#include <windows.h>

namespace core {

class OnlyThisUser {
public:
    OnlyThisUser() = default;
    ~OnlyThisUser();
    OnlyThisUser(const OnlyThisUser&) = delete;
    OnlyThisUser& operator=(const OnlyThisUser&) = delete;

    // False on failure, see GetLastError.
    bool make();

    SECURITY_ATTRIBUTES* attributes() { return &attributes_; }

private:
    SECURITY_ATTRIBUTES attributes_{};
    PSECURITY_DESCRIPTOR descriptor_ = nullptr;
};

}  // namespace core
