// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// One of the program's ends of the pipe. It serves one reader after the other. Every call
// returns at once; what takes time is started here and looked at in poll().

#pragma once

#include <windows.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

namespace core {

// Tells when the other side of a pipe has read all that was written to it. Windows knows
// that only as a call that waits, so a thread waits. It is made when it is first needed.
class ReadWatch {
public:
    ReadWatch() = default;
    ~ReadWatch();
    ReadWatch(const ReadWatch&) = delete;
    ReadWatch& operator=(const ReadWatch&) = delete;

    // False when there is no thread for it.
    bool begin(HANDLE pipe);
    // From begin() until all is read, or the connection has ended.
    bool runs();
    // The same, but what has happened since runs() was called last does not count yet.
    bool asked() const { return runs_; }
    HANDLE event() const { return done_; }
    // Ends the waiting on this pipe, and returns when it has ended.
    void stop(HANDLE pipe);

private:
    void run();

    HANDLE asked_ = nullptr;
    HANDLE done_ = nullptr;
    std::thread thread_;
    std::atomic<HANDLE> pipe_{nullptr};
    std::atomic<bool> end_{false};
    bool runs_ = false;
};

class PipeEnd {
public:
    enum class Event { None, Came, Left };

    PipeEnd() = default;
    ~PipeEnd() { close(); }
    PipeEnd(const PipeEnd&) = delete;
    PipeEnd& operator=(const PipeEnd&) = delete;

    // `first`: fails when the name exists already. False on failure, see GetLastError.
    bool create(const std::wstring& name, bool first, DWORD most, SECURITY_ATTRIBUTES* security);

    // Waits for a reader.
    void listen();

    // Has a reader come or left since the last call? Left also when the connection broke;
    // then drop() is the next call.
    Event poll();
    bool connected() const { return state_ == State::Connected; }

    // What the reader sent, until taken() is called.
    const uint8_t* bytes() const { return in_.data(); }
    size_t byteCount() const { return got_; }
    void taken() { got_ = 0; }
    // Starts to read, unless that runs already.
    void read();

    bool writing() const { return writing_; }
    void write(std::vector<uint8_t> bytes);

    // After a write: isRead() is false until the reader has taken all of it.
    void watchReading();
    bool isRead() { return !watch_.runs(); }

    // The events of all that runs.
    void addEvents(std::vector<HANDLE>& events) const;

    // Ends the connection, also in the middle of a write, and waits for the next reader.
    void drop();
    // Lets go of the pipe. What was written can still be read.
    void close();

private:
    enum class State { Closed, Idle, Listening, Connected };

    void cancel();

    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    HANDLE readEvent_ = nullptr;
    HANDLE writeEvent_ = nullptr;
    OVERLAPPED readWork_{};
    OVERLAPPED writeWork_{};
    std::array<uint8_t, 64 * 1024> in_{};
    std::vector<uint8_t> out_;
    ReadWatch watch_;
    State state_ = State::Closed;
    bool reading_ = false;  // a read runs, or the wait for a reader
    bool writing_ = false;
    bool here_ = false;     // a reader was there before the wait for it began
    bool broken_ = false;
    size_t got_ = 0;
};

}  // namespace core
