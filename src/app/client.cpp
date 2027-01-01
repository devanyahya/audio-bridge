// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "app/client.h"

#include <cstring>

namespace app {

namespace {
// Only 64-bit Windows, which is little endian like the format.
template <typename T>
T readAs(const uint8_t* bytes) {
    T value{};
    std::memcpy(&value, bytes, sizeof value);
    return value;
}
}  // namespace

Client::~Client() {
    if (pipe_ != INVALID_HANDLE_VALUE) CloseHandle(pipe_);
    if (thread_) CloseHandle(thread_);
}

bool Client::connect(const std::wstring& pipe) {
    for (int attempt = 0; attempt < 3; ++attempt) {
        pipe_ = CreateFileW(pipe.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                            SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        if (pipe_ != INVALID_HANDLE_VALUE) break;
        if (GetLastError() != ERROR_PIPE_BUSY) return false;
        WaitNamedPipeW(pipe.c_str(), 1000);
    }
    if (pipe_ == INVALID_HANDLE_VALUE) return false;
    // interrupt() needs the thread that waits, which is this one.
    return DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &thread_, 0, FALSE,
                           DUPLICATE_SAME_ACCESS) != 0;
}

bool Client::send(std::string_view json) { return write(core::textMessage(json)); }

bool Client::play(const core::PlayHead& head, const float* samples) {
    std::vector<uint8_t> message = core::playMessage(head);
    std::memcpy(message.data() + core::kHeadBytes + core::kPlayHeadBytes, samples,
                size_t{head.frames} * head.channels * sizeof(float));
    return write(message);
}

bool Client::write(const std::vector<uint8_t>& message) {
    DWORD count = 0;
    return WriteFile(pipe_, message.data(), static_cast<DWORD>(message.size()), &count, nullptr) &&
           count == message.size();
}

bool Client::read(uint8_t* bytes, size_t count) {
    while (count > 0) {
        if (interrupted_.load()) return false;
        DWORD got = 0;
        if (!ReadFile(pipe_, bytes, static_cast<DWORD>(count), &got, nullptr)) return false;
        bytes += got;
        count -= got;
    }
    return true;
}

Client::Got Client::next() {
    for (;;) {
        uint8_t head[core::kHeadBytes] = {};
        if (!read(head, sizeof head)) return Got::Ended;
        const auto length = readAs<uint32_t>(head + 4);
        const bool isText = std::memcmp(head, "TEXT", 4) == 0;
        const bool isSound = std::memcmp(head, "SND1", 4) == 0;
        const bool isPosition = std::memcmp(head, "POS1", 4) == 0;
        if (length > (isText ? core::kMostText : core::kMostSound)) return Got::Ended;
        body_.resize(length);
        if (!read(body_.data(), length)) return Got::Ended;
        if (isText) {
            json_.assign(reinterpret_cast<const char*>(body_.data()), body_.size());
            if (!core::json::parse(json_, text_)) return Got::Ended;
            return Got::Text;
        }
        if (isPosition) {
            if (length < core::kPositionBytes) return Got::Ended;
            const uint8_t* p = body_.data();
            position_.stream = readAs<uint32_t>(p);
            position_.buffer = readAs<uint32_t>(p + 4);
            position_.next = readAs<uint64_t>(p + 8);
            position_.time = readAs<int64_t>(p + 16);
            return Got::Position;
        }
        if (isSound) {
            if (length < core::kSoundHeadBytes) return Got::Ended;
            const uint8_t* p = body_.data();
            sound_.stream = readAs<uint32_t>(p);
            sound_.frames = readAs<uint32_t>(p + 4);
            sound_.channels = readAs<uint32_t>(p + 8);
            sound_.set = readAs<uint32_t>(p + 12);
            sound_.first = readAs<uint64_t>(p + 16);
            sound_.time = readAs<int64_t>(p + 24);
            const uint64_t samples = uint64_t{sound_.frames} * sound_.channels;
            if (samples != (length - core::kSoundHeadBytes) / sizeof(float)) return Got::Ended;
            return Got::Sound;
        }
    }
}

void Client::interrupt() {
    interrupted_.store(true);
    // The wait may begin just after a cancel, so it is cancelled until it is certain.
    for (int i = 0; i < 100 && !finished_.load(); ++i) {
        CancelSynchronousIo(thread_);
        Sleep(20);
    }
}

bool Client::textIs(std::string_view is) const { return field("is") == is; }

std::string Client::field(std::string_view name) const {
    const core::json::Value* value = text_.find(name);
    return value && value->is(core::json::Value::Type::String) ? value->string : std::string();
}

uint64_t Client::number(std::string_view name) const {
    const core::json::Value* value = text_.find(name);
    uint64_t result = 0;
    if (value) value->whole(1ull << 53, result);
    return result;
}

bool Client::isTrue(std::string_view name) const {
    const core::json::Value* value = text_.find(name);
    return value && value->is(core::json::Value::Type::Boolean) && value->boolean;
}

}  // namespace app
