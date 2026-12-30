// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// One opening of a driver, from loading it to letting it go.
//
// Everything the program asks of the driver happens on a thread made for this opening: a
// COM apartment with a hidden window and a message loop, as drivers expect. Nobody waits
// for that thread. It reports into a mailbox. When a driver hangs, the others forget the
// session; the thread stays with its driver, and should the driver ever come back, the
// thread finds that it is asked to close, lets the driver go and ends.

#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/crash.h"
#include "core/drivers.h"
#include "core/log.h"
#include "core/ring.h"

namespace core {

struct SessionReport {
    enum class What {
        Opened,      // info
        OpenFailed,  // inUse, text; the driver is let go already
        Closed,      // the driver is let go
        Panel,       // the settings window was opened
        NoPanel,     // the driver has none
        Rate,        // the card runs at another rate now
        Latency,     // latency
    };
    uint64_t session = 0;
    What what = What::Closed;
    DriverInfo info;
    bool inUse = false;
    std::string text;
    uint32_t latency = 0;
};

// Reports for the server, and the event that wakes it. Sessions share it, so that one
// that outlives the server still has a place to write to.
class Mailbox {
public:
    Mailbox();
    ~Mailbox();
    Mailbox(const Mailbox&) = delete;
    Mailbox& operator=(const Mailbox&) = delete;

    HANDLE event() const noexcept { return event_; }
    void wake() noexcept { SetEvent(event_); }
    void post(SessionReport report);
    std::vector<SessionReport> take();

private:
    HANDLE event_;
    std::mutex lock_;
    std::vector<SessionReport> reports_;
};

// What every session needs. Shared, because a thread that hangs may outlive the server.
struct SessionTools {
    std::shared_ptr<DriverSource> source;
    std::shared_ptr<Mailbox> mailbox;
    std::shared_ptr<Log> log;          // may be none
    std::shared_ptr<DriverNote> note;  // may be none
};

class Session {
public:
    // Returns at once; the report follows. Null when there is no thread or no place for it.
    static std::shared_ptr<Session> start(uint64_t id, std::string driver, SessionTools tools);
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    uint64_t id() const noexcept { return id_; }
    const std::string& driver() const noexcept { return driver_; }

    // These return at once and may be called from any thread.
    void askClose() noexcept;
    void askPanel() noexcept;
    bool ended() const noexcept { return ended_.load(); }      // the driver is let go
    bool inPanel() const noexcept { return inPanel_.load(); }  // it shows its settings window
    bool resetAsked() const noexcept { return resetAsked_.load(); }
    int64_t lastCall() const noexcept { return lastCall_.load(); }

    // Only after the report Opened, and only for one thread.
    BlockRing& ring() noexcept { return *ring_; }
    // Where the samples of a channel begin inside a block of the ring.
    size_t offset(size_t channel) const noexcept { return parts_[channel].offset; }

    // What the driver calls. For the callbacks in session.cpp.
    void onBuffer(ASIOInt32 half, const ASIOTime* time) noexcept;
    void onRate(ASIOSampleRate rate) noexcept;
    ASIOInt32 onMessage(ASIOInt32 selector, ASIOInt32 value) noexcept;

private:
    struct Part {
        const void* halves[2] = {nullptr, nullptr};
        size_t bytes = 0;  // 0: silent
        size_t offset = 0;
    };

    Session(uint64_t id, std::string driver, SessionTools tools, int place);

    void run();
    bool openDriver(bool& inUse, std::string& text);
    void serveDriver();
    void closeDriver();
    void showPanel();
    void checkRate();
    void checkLatency();
    std::string words();
    double readRate();
    void post(SessionReport::What what);
    void doing(const char* what);

    const uint64_t id_;
    const std::string driver_;
    const SessionTools tools_;
    const int place_;  // which set of callbacks is this session's
    HANDLE command_ = nullptr;

    // Of the driver's thread.
    HWND window_ = nullptr;
    IASIO* asio_ = nullptr;
    bool buffers_ = false;
    bool started_ = false;
    DriverInfo info_;

    // Written before the driver starts, only read after.
    double rate_ = 0;
    std::vector<Part> parts_;
    std::unique_ptr<BlockRing> ring_;

    std::atomic<bool> running_{false};
    std::atomic<bool> closeAsked_{false};
    std::atomic<bool> panelAsked_{false};
    std::atomic<bool> inPanel_{false};
    std::atomic<bool> resetAsked_{false};
    std::atomic<bool> rateAsked_{false};
    std::atomic<bool> latencyAsked_{false};
    std::atomic<bool> warned_{false};
    std::atomic<bool> ended_{false};
    std::atomic<bool> busy_{false};
    std::atomic<uint64_t> calls_{0};
    std::atomic<int64_t> lastCall_{0};
};

}  // namespace core
