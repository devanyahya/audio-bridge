// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "pipe_reader.h"

#include <cstdio>
#include <cstring>

namespace {
template <typename T>
T readAs(const uint8_t* bytes) {
    T value{};
    std::memcpy(&value, bytes, sizeof value);
    return value;
}
}  // namespace

bool PipeReader::connect(const std::wstring& pipe, DWORD patience) {
    leave();
    if (!event_) event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    const ULONGLONG until = GetTickCount64() + patience;
    for (;;) {
        pipe_ = CreateFileW(pipe.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                            FILE_FLAG_OVERLAPPED, nullptr);
        if (pipe_ != INVALID_HANDLE_VALUE) return true;
        error_ = GetLastError();
        if (GetTickCount64() >= until) return false;
        Sleep(10);
    }
}

void PipeReader::leave() {
    if (pipe_ != INVALID_HANDLE_VALUE) CloseHandle(pipe_);
    pipe_ = INVALID_HANDLE_VALUE;
    bytes_.clear();
    ended_ = false;
}

bool PipeReader::sendBytes(const void* bytes, size_t count) {
    OVERLAPPED work{};
    work.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DWORD written = 0;
    bool good = WriteFile(pipe_, bytes, static_cast<DWORD>(count), nullptr, &work) || GetLastError() == ERROR_IO_PENDING;
    if (good && WaitForSingleObject(work.hEvent, kPatience) != WAIT_OBJECT_0) CancelIoEx(pipe_, &work);
    good = good && GetOverlappedResult(pipe_, &work, &written, TRUE) && written == count;
    CloseHandle(work.hEvent);
    return good;
}

bool PipeReader::send(std::string_view json) {
    std::string message = "TEXT";
    const auto length = static_cast<uint32_t>(json.size());
    message.append(reinterpret_cast<const char*>(&length), 4);
    message += json;
    return sendBytes(message.data(), message.size());
}

bool PipeReader::play(uint32_t stream, uint32_t set, uint64_t first, uint32_t channels,
                      const std::vector<float>& samples) {
    const uint32_t head[] = {static_cast<uint32_t>(24 + samples.size() * 4),
                             stream,
                             static_cast<uint32_t>(samples.size() / channels),
                             channels,
                             set,
                             static_cast<uint32_t>(first),
                             static_cast<uint32_t>(first >> 32)};
    std::vector<uint8_t> message(4 + sizeof head + samples.size() * 4);
    std::memcpy(message.data(), "OUT1", 4);
    std::memcpy(message.data() + 4, head, sizeof head);
    if (!samples.empty()) std::memcpy(message.data() + 4 + sizeof head, samples.data(), samples.size() * 4);
    return sendBytes(message.data(), message.size());
}

bool PipeReader::fill(size_t count, ULONGLONG until) {
    while (bytes_.size() < count && !ended_) {
        uint8_t part[16 * 1024];
        OVERLAPPED work{};
        work.hEvent = event_;
        ResetEvent(event_);
        if (!ReadFile(pipe_, part, static_cast<DWORD>(sizeof part), nullptr, &work) &&
            GetLastError() != ERROR_IO_PENDING) {
            ended_ = true;
            break;
        }
        const ULONGLONG time = GetTickCount64();
        if (WaitForSingleObject(event_, time < until ? static_cast<DWORD>(until - time) : 0) != WAIT_OBJECT_0) {
            CancelIoEx(pipe_, &work);
        }
        DWORD got = 0;
        if (GetOverlappedResult(pipe_, &work, &got, TRUE)) {
            bytes_.insert(bytes_.end(), part, part + got);
        } else if (GetLastError() == ERROR_OPERATION_ABORTED) {
            return false;
        } else {
            ended_ = true;
        }
    }
    return bytes_.size() >= count;
}

PipeReader::Got PipeReader::next(DWORD patience) {
    if (!connected()) return Got::Ended;
    const ULONGLONG until = GetTickCount64() + patience;
    if (!fill(8, until)) return ended_ ? Got::Ended : Got::Nothing;
    const auto length = readAs<uint32_t>(bytes_.data() + 4);
    if (!fill(8 + size_t{length}, until)) return ended_ ? Got::Ended : Got::Nothing;
    const std::string kind(reinterpret_cast<const char*>(bytes_.data()), 4);
    const uint8_t* body = bytes_.data() + 8;
    Got got = Got::Ended;
    if (kind == "TEXT" && length <= 64 * 1024) {
        raw.assign(reinterpret_cast<const char*>(body), length);
        if (core::json::parse(raw, text) && text.is(core::json::Value::Type::Object)) got = Got::Text;
    } else if (kind == "SND1" && length >= 32 && length <= 16 * 1024 * 1024) {
        sound.stream = readAs<uint32_t>(body);
        sound.frames = readAs<uint32_t>(body + 4);
        sound.channels = readAs<uint32_t>(body + 8);
        sound.set = readAs<uint32_t>(body + 12);
        sound.first = readAs<uint64_t>(body + 16);
        sound.time = readAs<int64_t>(body + 24);
        if (uint64_t{sound.frames} * sound.channels * 4 == length - 32) {
            sound.samples.resize(size_t{sound.frames} * sound.channels);
            std::memcpy(sound.samples.data(), body + 32, length - 32);
            got = Got::Sound;
        }
    }
    if (kind == "POS1" && length == 24) {
        position.stream = readAs<uint32_t>(body);
        position.buffer = readAs<uint32_t>(body + 4);
        position.next = readAs<uint64_t>(body + 8);
        position.time = readAs<int64_t>(body + 16);
        got = Got::Position;
    }
    if (got == Got::Ended) std::printf("    a message that is not in the format: %s, %u bytes\n", kind.c_str(), length);
    bytes_.erase(bytes_.begin(), bytes_.begin() + 8 + static_cast<std::ptrdiff_t>(length));
    return got;
}

bool PipeReader::hears(std::string_view is, DWORD patience) {
    const ULONGLONG until = GetTickCount64() + patience;
    for (;;) {
        const ULONGLONG time = GetTickCount64();
        const Got got = next(time < until ? static_cast<DWORD>(until - time) : 0);
        if (got == Got::Sound || got == Got::Position) continue;
        if (got == Got::Text && field("is") == is) return true;
        std::printf("    waited for \"%.*s\", but: %s\n", static_cast<int>(is.size()), is.data(),
                    got == Got::Text      ? raw.c_str()
                    : got == Got::Nothing ? "nothing came"
                                          : "the connection ended");
        return false;
    }
}

bool PipeReader::asks(std::string_view json, std::string_view is, DWORD patience) {
    return send(json) && hears(is, patience);
}

bool PipeReader::hearsSound(DWORD patience) {
    const Got got = next(patience);
    if (got == Got::Sound) return true;
    std::printf("    waited for sound, but: %s\n", got == Got::Text      ? raw.c_str()
                                                   : got == Got::Nothing ? "nothing came"
                                                                         : "the connection ended");
    return false;
}

bool PipeReader::hearsPosition(DWORD patience) {
    const Got got = next(patience);
    if (got == Got::Position) return true;
    std::printf("    waited for a position, but: %s\n", got == Got::Text      ? raw.c_str()
                                                        : got == Got::Nothing ? "nothing came"
                                                        : got == Got::Sound   ? "sound"
                                                                              : "the connection ended");
    return false;
}

bool PipeReader::silent(DWORD time) {
    const Got got = next(time);
    if (got == Got::Text) std::printf("    nothing should come, but: %s\n", raw.c_str());
    return got == Got::Nothing;
}

bool PipeReader::ended(DWORD patience) {
    const ULONGLONG until = GetTickCount64() + patience;
    for (;;) {
        const ULONGLONG time = GetTickCount64();
        if (time >= until) return false;
        if (next(static_cast<DWORD>(until - time)) == Got::Ended) return true;
    }
}

std::string PipeReader::field(std::string_view name) const {
    const core::json::Value* value = text.find(name);
    return value && value->is(core::json::Value::Type::String) ? value->string : std::string();
}

double PipeReader::number(std::string_view name) const {
    const core::json::Value* value = text.find(name);
    return value && value->is(core::json::Value::Type::Number) ? value->number : -1;
}

size_t PipeReader::count(std::string_view name) const {
    const core::json::Value* value = text.find(name);
    return value ? value->items.size() : 0;
}
