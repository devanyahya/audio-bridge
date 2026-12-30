// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// When a driver takes the program down.
//
// A driver runs inside this process. When it touches memory it must not touch, nobody knows
// what else it has already written over, or which locks it still holds. To stop only its
// thread and go on would look well and could hand on wrong sound, or hang at the next call.
// So the program does not go on. It writes what happened into the log and ends at once, with
// an exit code that is not 0. The readers see their connection end, and whoever started the
// program may start it again.
//
// Some crashes leave no time for a last word. Therefore a small file, the note, says all the
// time which driver is in use and how far it is. It is written before a driver is loaded and
// removed when the driver is let go. A note that is still there at the next start names the
// driver that was in use when the program did not end as it should.

#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace core {

// The exit codes of the program. Those who start it decide by them whether to try again:
// 0 only when it ended as it should.
enum ExitCode : int {
    kEndedWell = 0,
    kFailed = 1,       // it could not start, or could not do what the command line asked
    kWrongCommand = 2,
    kDriverHung = 3,   // it ended, but a driver has never come back
    kCrashed = 4,
};

// From now on a crash of any thread writes one line into `logFile` and ends the process
// with kCrashed.
void watchForCrashes(const std::wstring& logFile);

class DriverNote {
public:
    explicit DriverNote(std::wstring file);
    DriverNote(const DriverNote&) = delete;
    DriverNote& operator=(const DriverNote&) = delete;

    // What the run before has left, one sentence for each driver, and removes it.
    std::vector<std::string> takeLast();

    // `doing` goes on after the name: "was being opened".
    void set(uint64_t session, const std::string& driver, const std::string& doing);
    void clear(uint64_t session);
    void clearAll();

private:
    struct Line {
        uint64_t session;
        std::string text;
    };
    void write() const;

    const std::wstring file_;
    std::mutex lock_;
    std::vector<Line> lines_;
};

}  // namespace core
