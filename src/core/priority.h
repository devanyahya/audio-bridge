// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// Sound on a computer whose processors are all busy.
//
// Windows has a service (MMCSS) that gives threads which carry sound their turn before
// others. The thread that brings the sound from the driver to the readers asks for it. The
// thread on which the driver calls belongs to the driver, which sees to it itself.

#pragma once

#include <windows.h>

#include <string>

namespace core {

// For the thread that makes it, as long as it lives.
class SoundPriority {
public:
    SoundPriority();
    ~SoundPriority();
    SoundPriority(const SoundPriority&) = delete;
    SoundPriority& operator=(const SoundPriority&) = delete;

    // The service took the thread. Otherwise it only has a somewhat higher priority.
    bool byService() const { return task_ != nullptr; }
    // One sentence for the log.
    std::string words() const;

private:
    HMODULE library_ = nullptr;
    HANDLE task_ = nullptr;
    DWORD error_ = 0;
};

}  // namespace core
