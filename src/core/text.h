// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// Text: UTF-8 inside the program, UTF-16 for Windows, the system's code page from drivers.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace core {

bool validUtf8(std::string_view text) noexcept;

std::wstring wide(std::string_view utf8);
std::string narrow(std::wstring_view utf16);

// A text a driver has written into `size` bytes. It may lack the zero at its end.
// Control characters become spaces, spaces at the end go.
std::string fromDriver(const char* text, size_t size);

// What Windows says about an error, in English when it can, with the number.
std::string windowsError(uint32_t code);

}  // namespace core
