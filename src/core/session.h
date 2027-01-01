// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// One opening of a driver, from loading it to letting it go.
//
// Everything the program asks of the driver happens on a thread made for this opening: a
// COM apartment with a hidden window and a message loop, as drivers expect. Nobody waits
// for that thread. It reports into a mailbox. When a driver hangs, the others forget the
// session; the thread stays with its driver, and should the driver ever come back, the
// thread finds that it is asked to close, lets the driver go and ends.
//
// A driver gets the buffers of all channels at once, and only while it stands still. So a
// driver that runs with its inputs alone is stopped for a moment when its outputs are
// wanted too. When it does not start with them it runs on with the inputs alone.

#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/crash.h"
#include "core/drivers.h"
#include "core/holes.h"
#include "core/log.h"
#include "core/outputs.h"
#include "core/ring.h"

namespace core {

struct SessionReport {
    enum class What {
        Opened,      // info, started; also after askOutputs(). text: why without the outputs
        OpenFailed,  // inUse, text; the driver is let go already
        Closed,      // the driver is let go
        Panel,       // the settings window was opened
        NoPanel,     // the driver has none
        Rate,        // the card runs at another rate now
        Latency,     // latency, outputLatency
    };
    uint64_t session = 0;
    What what = What::Closed;
    DriverInfo info;
    bool inUse = false;
    std::string text;
    uint32_t latency = 0;
    uint32_t outputLatency = 0;
    int64_t started = 0;  // when the driver was started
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
    static std::shared_ptr<Session> start(uint64_t id, std::string driver, bool outputs, SessionTools tools);
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    uint64_t id() const noexcept { return id_; }
    const std::string& driver() const noexcept { return driver_; }

    // These return at once and may be called from any thread.
    void askClose() noexcept;
    void askPanel() noexcept;
    // Stops the driver and starts it with its outputs. The report is Opened again, or
    // OpenFailed when it does not even start as before.
    void askOutputs() noexcept;
    bool ended() const noexcept { return ended_.load(); }      // the driver is let go
    bool inPanel() const noexcept { return inPanel_.load(); }  // it shows its settings window
    bool resetAsked() const noexcept { return resetAsked_.load(); }
    int64_t lastCall() const noexcept { return lastCall_.load(); }

    // Only after the report Opened and until the next question, and only for one thread.
    BlockRing& ring() noexcept { return *ring_; }
    Outputs* outputs() noexcept { return outputs_.get(); }  // null while they are not open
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

    // Why something did not work.
    struct Failure {
        bool inUse = false;
        std::string text;
    };

    Session(uint64_t id, std::string driver, bool outputs, SessionTools tools, int place);

    void run();
    bool loadDriver(Failure& failure);
    bool startEitherWay(bool withOutputs, Failure& failure);
    bool startDriver(bool withOutputs, Failure& failure);
    Channel describe(ASIOInt32 number, bool input);
    bool serveDriver(Failure& failure);
    void stopDriver();
    void showPanel();
    void checkRate();
    void checkLatency();
    std::string words();
    double readRate();
    void post(SessionReport::What what);
    void postOpened();
    void doing(const char* what);
    void silence(size_t half) noexcept;

    const uint64_t id_;
    const std::string driver_;
    const bool outputsFirst_;  // open it with its outputs from the start
    const SessionTools tools_;
    const int place_;  // which set of callbacks is this session's
    HANDLE command_ = nullptr;

    // Of the driver's thread.
    HWND window_ = nullptr;
    IASIO* asio_ = nullptr;
    bool buffers_ = false;
    bool started_ = false;
    DriverInfo info_;
    ASIOInt32 inputs_ = 0;      // so many the card has
    int64_t startedAt_ = 0;
    std::string whyNoOutputs_;  // empty: they were not asked for, or are open

    // Written before the driver starts, only read after.
    double rate_ = 0;
    uint32_t frames_ = 0;
    std::vector<Part> parts_;
    std::unique_ptr<BlockRing> ring_;
    std::unique_ptr<Outputs> outputs_;
    bool sayReady_ = false;  // the driver wants to hear when its outputs are filled

    // Only of the callback.
    HoleFinder holes_;
    uint64_t next_ = 0;  // number of the next frame

    std::atomic<bool> running_{false};
    std::atomic<bool> outputsOpen_{false};  // the driver's output buffers may be written
    std::atomic<bool> closeAsked_{false};
    std::atomic<bool> panelAsked_{false};
    std::atomic<bool> outputsAsked_{false};
    std::atomic<bool> inPanel_{false};
    std::atomic<bool> resetAsked_{false};
    std::atomic<bool> rateAsked_{false};
    std::atomic<bool> latencyAsked_{false};
    std::atomic<bool> warned_{false};
    std::atomic<bool> ended_{false};
    std::atomic<int> busy_{-1};  // the half a call is working on, -1: none
    std::atomic<uint64_t> missed_{0};  // calls that came while another one was working
    std::atomic<int64_t> lastCall_{0};
};

}  // namespace core
