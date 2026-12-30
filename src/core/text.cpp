// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "core/text.h"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <iterator>
#include <limits>

namespace core {

bool validUtf8(std::string_view text) noexcept {
    size_t at = 0;
    while (at < text.size()) {
        const auto first = static_cast<unsigned char>(text[at]);
        if (first < 0x80) {
            ++at;
            continue;
        }
        size_t more = 0;
        uint32_t code = 0;
        if (first >= 0xC2 && first <= 0xDF) {
            more = 1;
            code = first & 0x1Fu;
        } else if (first >= 0xE0 && first <= 0xEF) {
            more = 2;
            code = first & 0x0Fu;
        } else if (first >= 0xF0 && first <= 0xF4) {
            more = 3;
            code = first & 0x07u;
        } else {
            return false;
        }
        if (text.size() - at <= more) return false;
        for (size_t i = 1; i <= more; ++i) {
            const auto next = static_cast<unsigned char>(text[at + i]);
            if ((next & 0xC0u) != 0x80u) return false;
            code = code << 6 | (next & 0x3Fu);
        }
        if (more == 2 && (code < 0x800 || (code >= 0xD800 && code <= 0xDFFF))) return false;
        if (more == 3 && (code < 0x10000 || code > 0x10FFFF)) return false;
        at += more + 1;
    }
    return true;
}

namespace {

std::wstring toWide(UINT page, std::string_view text) {
    if (text.empty() || text.size() > static_cast<size_t>(std::numeric_limits<int>::max())) return {};
    const int size = static_cast<int>(text.size());
    const int length = MultiByteToWideChar(page, 0, text.data(), size, nullptr, 0);
    if (length <= 0) return {};
    std::wstring result(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(page, 0, text.data(), size, result.data(), length);
    return result;
}

}  // namespace

std::wstring wide(std::string_view utf8) { return toWide(CP_UTF8, utf8); }

std::string narrow(std::wstring_view utf16) {
    if (utf16.empty() || utf16.size() > static_cast<size_t>(std::numeric_limits<int>::max())) return {};
    const int size = static_cast<int>(utf16.size());
    const int length = WideCharToMultiByte(CP_UTF8, 0, utf16.data(), size, nullptr, 0, nullptr, nullptr);
    if (length <= 0) return {};
    std::string result(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, utf16.data(), size, result.data(), length, nullptr, nullptr);
    return result;
}

std::string fromDriver(const char* text, size_t size) {
    size_t length = 0;
    while (length < size && text[length] != '\0') ++length;
    std::wstring result = toWide(CP_ACP, std::string_view(text, length));
    for (wchar_t& c : result) {
        if (c < 0x20 || c == 0x7F) c = L' ';
    }
    while (!result.empty() && result.back() == L' ') result.pop_back();
    return narrow(result);
}

std::string windowsError(uint32_t code) {
    wchar_t text[512] = {};
    constexpr DWORD flags = FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    DWORD length = FormatMessageW(flags, nullptr, code, MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), text,
                                  static_cast<DWORD>(std::size(text)), nullptr);
    if (length == 0) {
        length = FormatMessageW(flags, nullptr, code, 0, text, static_cast<DWORD>(std::size(text)), nullptr);
    }
    while (length > 0 && (text[length - 1] <= L' ' || text[length - 1] == L'.')) --length;
    char number[32] = {};
    std::snprintf(number, sizeof number, "0x%08lX", static_cast<unsigned long>(code));
    if (length == 0) return std::string("Windows error ") + number + ".";
    return narrow(std::wstring_view(text, length)) + " (" + number + ").";
}

}  // namespace core
