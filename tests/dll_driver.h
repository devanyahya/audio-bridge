// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// A driver taken straight from its DLL, without the registry. Only the tests can do this.

#pragma once

#include <string>

#include "core/drivers.h"

class DllDriver final : public core::DriverSource {
public:
    DllDriver(std::string name, std::wstring dll, const CLSID& id);

    core::DriverList list() override;
    HRESULT create(const std::string& name, IASIO** driver) override;

private:
    const std::string name_;
    const std::wstring dll_;
    const CLSID id_;
};

// A file beside the test program.
std::wstring besideThisProgram(const std::wstring& file);
