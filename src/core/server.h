// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// The heart of the program: the readers on one side, the one driver on the other. Who plays
// is a reader too.
//
// One thread does all of it and never waits for a reader or for a driver. A driver is
// asked through its Session, a reader through its PipeEnd; both are only looked at here.

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/crash.h"
#include "core/drivers.h"
#include "core/log.h"
#include "core/message.h"
#include "core/outbox.h"
#include "core/pipe_end.h"
#include "core/session.h"

namespace core {

struct ServerOptions {
    std::wstring pipe;    // the whole name, \\.\pipe\...
    std::string program;  // for `hello`
    std::string version;
    std::shared_ptr<DriverSource> source;
    // Called on the server's thread when status() has changed. Must return at once.
    std::function<void()> changed;
    std::shared_ptr<Log> log;          // may be none
    std::shared_ptr<DriverNote> note;  // may be none

    // In milliseconds. The first two are written in FORMAT.md; only tests change them.
    uint32_t answerTime = 10'000;  // a driver that takes longer does not answer
    uint32_t retryTime = 3'000;    // between two tries to open a driver that is gone
    uint32_t silenceTime = 2'000;  // a driver that has not called for so long is gone
};

// The loudest sample of each input since somebody looked. Written by the server's thread.
struct Levels {
    explicit Levels(size_t channels) : peaks(channels) {}
    std::vector<std::atomic<float>> peaks;
};

struct Status {
    enum class Driver { Closed, Opening, Open, Closing, Waiting };

    Driver driver = Driver::Closed;
    std::string name;  // of the driver that is wanted, open or not
    DriverInfo info;   // Open: what is open
    std::shared_ptr<Levels> levels;
    bool shown = false;      // the program's own window holds the driver
    uint32_t readers = 0;    // connected
    uint32_t using_ = 0;     // of them, those that have the driver open
    uint32_t playing = 0;    // of them, those that play on its outputs
    int64_t aloneSince = 0;  // when the last reader left, or the start; 0 while one is connected
    std::string errorCode;   // why the window did not get what it asked for last, or empty
    std::string errorText;
    std::string errorDriver;  // with `other-driver`: the one that is open

    // Nobody has been connected for so long.
    bool aloneFor(int64_t span) const;
};

class Server {
public:
    enum class Started { Yes, NameTaken, Failed };

    explicit Server(ServerOptions options);
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    Started start();
    void stop();

    // After stop(): a driver still hangs on a thread of this process. Leaving the process
    // in the usual way could then wait for ever; TerminateProcess does not.
    bool driverHangs() const { return hangs_.load(); }
    // With which code the program ends after that.
    ExitCode exitCode() const { return driverHangs() ? kDriverHung : kEndedWell; }

    // For the program's own window. They return at once, status() tells what came of it.
    void show(std::string driver);  // opens the driver, or joins, and keeps it open
    void unshow();
    void panel();
    Status status() const;

private:
    static constexpr DWORD kReaders = 16;

    struct Reader {
        PipeEnd pipe;
        MessageCutter in;
        Outbox out;
        uint64_t id = 0;      // counts connections, never used twice. 0: nobody is there
        bool joined = false;  // has the driver open
        std::vector<uint32_t> channels;  // the choice of the last `listen`
        uint32_t set = 0;
        bool end = false;  // the connection is to be ended

        bool outputs = false;  // wants them open
        std::vector<uint32_t> playing;  // the choice of the last `play`
        uint32_t playSet = 0;
        uint32_t every = 0;      // frames between two positions
        uint64_t told = 0;       // the last position it was told
        uint64_t late = 0;       // frames that came too late
        Voice* voice = nullptr;  // where its sound goes. Null while the outputs are not open

        bool listens() const { return joined && !channels.empty(); }
        bool plays() const { return joined && !playing.empty(); }
    };
    // Somebody who waits for an answer. Reader 0 is the program's window.
    struct Waiter {
        uint64_t reader = 0;
        std::string id;
        int64_t until = 0;
        bool outputs = false;  // it asked for them too
    };
    struct Request {
        enum class What { Show, Unshow, Panel };
        What what = What::Unshow;
        std::string driver;
    };
    using State = Status::Driver;

    // The turn of the thread.
    void run();
    void wait();
    void shutDown();

    void request(Request::What what, std::string driver);
    void takeRequests();
    void takeReports();
    void watchDriver();
    void serveReader(Reader& reader);
    void sendTo(Reader& reader);
    void welcome(Reader& reader);
    void dropReader(Reader& reader);

    // Commands.
    void handle(Reader& reader, const Command& command);
    void askOpen(uint64_t reader, const std::string& id, const std::string& driver, bool outputs);
    void join(const Waiter& waiter);
    void askReopen(Reader& reader, const std::string& id);
    void askPanel(uint64_t reader, const std::string& id);
    void askListen(Reader& reader, const Command& command);
    void askPlay(Reader& reader, const Command& command);
    void askClose(Reader& reader, const std::string& id);

    // The driver.
    void beginOpen();
    void opened(SessionReport report);
    void addOutputs();
    bool couldHaveOutputs() const;
    bool wantsOutputs() const;
    void openFailed(const std::string& code, const std::string& text);
    void beginClose(const char* why);
    void sessionGone();
    void giveUp();
    void letGoIfUnneeded();
    void tryLater();
    int64_t goneAt() const;
    bool needed() const;
    bool anyJoined() const;

    // Sound.
    void pumpSound();
    void handOn(const BlockRing::Slot& slot);
    void measure();
    bool play(Reader& reader, const MessageCutter::Piece& piece);
    void beginToPlay(Reader& reader);
    void letGo(Reader& reader);
    void stopToPlay(Reader& reader);
    void tellPosition(Reader& reader);

    // Answers.
    Reader* find(uint64_t id);
    void say(uint64_t reader, const std::string& json);
    void fail(uint64_t reader, const std::string& id, const std::string& code, const std::string& text,
              const std::string& otherDriver = {});
    void sayToJoined(const std::string& json);
    void answerPanel(bool shown);
    void log(const std::string& line);
    void logHoles();
    size_t owedTo(uint64_t reader) const;
    void forget(uint64_t reader);

    const DriverList& drivers();
    void changed() { changed_ = true; }
    void publish();

    const ServerOptions options_;
    const std::shared_ptr<Mailbox> mailbox_;
    std::array<std::unique_ptr<Reader>, kReaders> readers_;
    std::thread thread_;
    std::atomic<bool> quit_{false};
    std::atomic<bool> hangs_{false};

    std::mutex requestLock_;
    std::vector<Request> requests_;

    mutable std::mutex statusLock_;
    Status status_;

    // From here on: only the server's thread.
    uint64_t lastReader_ = 0;
    uint64_t lastSession_ = 0;
    int64_t aloneSince_ = 0;
    bool again_ = false;  // something is left to do at once
    bool changed_ = true;

    State state_ = State::Closed;
    std::string target_;  // the driver that is wanted; empty: any may come
    std::shared_ptr<Session> session_;
    std::vector<std::shared_ptr<Session>> hanging_;
    std::vector<Waiter> waiters_;  // for the driver to be open
    std::vector<Waiter> panelWaiters_;
    bool shown_ = false;
    std::string closedDriver_;  // of the last `closed`
    std::string why_ = "left";
    int64_t openedAt_ = 0;
    int64_t until_ = 0;  // Opening, Closing: the driver must have answered. Waiting: the next try
    std::deque<int64_t> selfOpened_;  // when the program opened again by itself
    bool adding_ = false;    // Opening: the driver ran already and is to get its outputs
    bool refused_ = false;   // it did not start with them, and is not asked again while it is open

    DriverInfo info_;  // of the driver that is open, or was last
    uint32_t stream_ = 0;
    uint64_t first_ = 0;      // number of the next frame, for inputs and outputs
    int64_t time_ = 0;        // when the driver wanted the buffer before it
    std::vector<float> planes_;  // one buffer of every channel, channel by channel
    std::vector<uint8_t> wanted_;
    std::shared_ptr<Levels> levels_;

    std::string lastFailure_;  // of an opening, so that the log does not repeat it every three seconds
    uint64_t holeCount_ = 0;   // not in the log yet
    uint64_t holeFrames_ = 0;
    int64_t nextHoleLog_ = 0;

    std::string errorCode_;  // for the window
    std::string errorText_;
    std::string errorDriver_;

    DriverList drivers_;
    bool listed_ = false;  // the list stands in the log
    int64_t driversUntil_ = 0;
    std::vector<HANDLE> events_;
};

}  // namespace core
