// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "core/pipe_end.h"

#include <utility>

namespace core {

namespace {
// What Windows keeps for a reader before a write has to wait. Small, because sound that
// stands here is old already.
constexpr DWORD kPipeBytes = 64 * 1024;
}  // namespace

bool PipeEnd::create(const std::wstring& name, bool first, DWORD most, SECURITY_ATTRIBUTES* security) {
    close();
    readEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    writeEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!readEvent_ || !writeEvent_) return false;
    pipe_ = CreateNamedPipeW(
        name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0u),
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, most, kPipeBytes,
        kPipeBytes, 0, security);
    if (pipe_ == INVALID_HANDLE_VALUE) return false;
    state_ = State::Idle;
    return true;
}

void PipeEnd::listen() {
    if (state_ != State::Idle) return;
    got_ = 0;
    broken_ = false;
    here_ = false;
    for (int attempt = 0; attempt < 4; ++attempt) {
        readWork_ = {};
        readWork_.hEvent = readEvent_;
        ResetEvent(readEvent_);
        const BOOL done = ConnectNamedPipe(pipe_, &readWork_);
        const DWORD error = done ? ERROR_PIPE_CONNECTED : GetLastError();
        if (error == ERROR_IO_PENDING) {
            reading_ = true;
            state_ = State::Listening;
            return;
        }
        if (error == ERROR_PIPE_CONNECTED) {
            here_ = true;
            SetEvent(readEvent_);
            state_ = State::Listening;
            return;
        }
        // A reader came and went before anybody looked.
        DisconnectNamedPipe(pipe_);
    }
    // Still Idle: poll() tries again the next time.
}

PipeEnd::Event PipeEnd::poll() {
    DWORD count = 0;
    if (state_ == State::Idle) listen();
    if (state_ == State::Listening) {
        if (here_) {
            here_ = false;
            state_ = State::Connected;
            return Event::Came;
        }
        if (GetOverlappedResult(pipe_, &readWork_, &count, FALSE)) {
            reading_ = false;
            state_ = State::Connected;
            return Event::Came;
        }
        if (GetLastError() != ERROR_IO_INCOMPLETE) {
            reading_ = false;
            DisconnectNamedPipe(pipe_);
            state_ = State::Idle;
        }
        return Event::None;
    }
    if (state_ != State::Connected) return Event::None;

    if (writing_) {
        if (GetOverlappedResult(pipe_, &writeWork_, &count, FALSE)) {
            writing_ = false;
            if (count != out_.size()) broken_ = true;
        } else if (GetLastError() != ERROR_IO_INCOMPLETE) {
            writing_ = false;
            broken_ = true;
        }
    }
    if (reading_) {
        if (GetOverlappedResult(pipe_, &readWork_, &count, FALSE)) {
            reading_ = false;
            got_ = count;
        } else if (GetLastError() != ERROR_IO_INCOMPLETE) {
            reading_ = false;
            broken_ = true;
        }
    }
    return broken_ ? Event::Left : Event::None;
}

void PipeEnd::read() {
    if (state_ != State::Connected || reading_ || broken_ || got_ > 0) return;
    readWork_ = {};
    readWork_.hEvent = readEvent_;
    // Done at once or later: poll() finds both the same way.
    if (ReadFile(pipe_, in_.data(), static_cast<DWORD>(in_.size()), nullptr, &readWork_) ||
        GetLastError() == ERROR_IO_PENDING) {
        reading_ = true;
    } else {
        broken_ = true;
        SetEvent(readEvent_);
    }
}

void PipeEnd::write(std::vector<uint8_t> bytes) {
    if (state_ != State::Connected || writing_ || broken_ || bytes.empty()) return;
    out_ = std::move(bytes);
    writeWork_ = {};
    writeWork_.hEvent = writeEvent_;
    if (WriteFile(pipe_, out_.data(), static_cast<DWORD>(out_.size()), nullptr, &writeWork_) ||
        GetLastError() == ERROR_IO_PENDING) {
        writing_ = true;
    } else {
        broken_ = true;
        SetEvent(readEvent_);
    }
}

void PipeEnd::addEvents(std::vector<HANDLE>& events) const {
    if (reading_ || here_ || broken_) events.push_back(readEvent_);
    if (writing_) events.push_back(writeEvent_);
}

void PipeEnd::cancel() {
    if (!reading_ && !writing_) return;
    CancelIoEx(pipe_, nullptr);
    // A cancelled read or write of a pipe ends at once. The memory it uses must stay until then.
    DWORD count = 0;
    if (reading_) GetOverlappedResult(pipe_, &readWork_, &count, TRUE);
    if (writing_) GetOverlappedResult(pipe_, &writeWork_, &count, TRUE);
    reading_ = false;
    writing_ = false;
}

void PipeEnd::drop() {
    if (state_ == State::Closed) return;
    cancel();
    DisconnectNamedPipe(pipe_);
    out_ = {};
    state_ = State::Idle;
    listen();
}

void PipeEnd::close() {
    if (pipe_ != INVALID_HANDLE_VALUE) {
        cancel();
        CloseHandle(pipe_);
        pipe_ = INVALID_HANDLE_VALUE;
    }
    if (readEvent_) CloseHandle(readEvent_);
    if (writeEvent_) CloseHandle(writeEvent_);
    readEvent_ = nullptr;
    writeEvent_ = nullptr;
    state_ = State::Closed;
    here_ = false;
    broken_ = false;
    got_ = 0;
}

}  // namespace core
