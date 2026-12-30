// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "core/server.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <system_error>
#include <utility>

#include "core/clock.h"
#include "core/convert.h"
#include "core/json.h"
#include "core/security.h"

namespace core {

namespace {

constexpr int kCommandsPerTurn = 8;                   // of one reader, then the others and the sound
constexpr size_t kTextPause = 64 * 1024;              // so much unread text, and its commands wait
constexpr size_t kMostTextWaiting = 4 * 1024 * 1024;  // so much, and the reader is given up
constexpr size_t kMostOwed = 8;                       // answers one reader may wait for at once
constexpr int64_t kPanelPatience = kSecond;  // a settings window that has not come back by then is open
constexpr int64_t kGoodbye = kSecond / 2;    // for the last words when the program ends
constexpr int64_t kLastClose = 3 * kSecond;  // for the driver when the program ends

// A driver that asks for a reset each time it is opened must not keep the card spinning:
// after so many openings of this kind in ten seconds the next one waits as after `gone`.
constexpr size_t kMostSelfOpened = 3;
constexpr int64_t kSelfOpenedSpan = 10 * kSecond;

constexpr int64_t kHoleLogSpan = 10 * kSecond;  // holes come in swarms: one line for all in this time

std::string inQuotes(const std::string& name) { return "\"" + name + "\""; }

// "Int32LSB", or all that occur.
std::string sampleTypes(const std::vector<Channel>& channels) {
    std::string result;
    std::vector<ASIOSampleType> seen;
    for (const Channel& channel : channels) {
        if (std::find(seen.begin(), seen.end(), channel.type) != seen.end()) continue;
        seen.push_back(channel.type);
        if (!result.empty()) result += ", ";
        result += sampleTypeName(channel.type);
        if (!channel.supported) result += " (not supported, silent)";
    }
    return result;
}

int64_t milliseconds(uint32_t count) { return static_cast<int64_t>(count) * kMillisecond; }

// Windows gives threads that carry sound their turn before others.
void raiseThread() {
    const HMODULE library = LoadLibraryExW(L"avrt.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!library) return;
    using Function = HANDLE(WINAPI*)(LPCWSTR, LPDWORD);
    const auto set = reinterpret_cast<Function>(
        reinterpret_cast<void*>(GetProcAddress(library, "AvSetMmThreadCharacteristicsW")));
    DWORD task = 0;
    if (set) set(L"Audio", &task);
}

}  // namespace

bool Status::aloneFor(int64_t span) const { return aloneSince != 0 && now() - aloneSince >= span; }

Server::Server(ServerOptions options) : options_(std::move(options)), mailbox_(std::make_shared<Mailbox>()) {
    for (std::unique_ptr<Reader>& reader : readers_) reader = std::make_unique<Reader>();
}

Server::~Server() { stop(); }

Server::Started Server::start() {
    OnlyThisUser user;
    if (!mailbox_->event() || !user.make()) return Started::Failed;

    // All ends are made now and kept until the program ends, so the name is never free.
    for (size_t i = 0; i < readers_.size(); ++i) {
        const bool first = i == 0;
        if (readers_[i]->pipe.create(options_.pipe, first, kReaders, user.attributes())) continue;
        const DWORD error = GetLastError();
        for (std::unique_ptr<Reader>& reader : readers_) reader->pipe.close();
        const bool taken = first && (error == ERROR_ACCESS_DENIED || error == ERROR_PIPE_BUSY);
        return taken ? Started::NameTaken : Started::Failed;
    }
    try {
        thread_ = std::thread([this] { run(); });
    } catch (const std::system_error&) {
        for (std::unique_ptr<Reader>& reader : readers_) reader->pipe.close();
        return Started::Failed;
    }
    return Started::Yes;
}

void Server::stop() {
    quit_.store(true);
    mailbox_->wake();
    if (thread_.joinable()) thread_.join();
}

void Server::request(Request::What what, std::string driver) {
    {
        const std::lock_guard<std::mutex> guard(requestLock_);
        requests_.push_back({what, std::move(driver)});
    }
    mailbox_->wake();
}

void Server::show(std::string driver) { request(Request::What::Show, std::move(driver)); }
void Server::unshow() { request(Request::What::Unshow, {}); }
void Server::panel() { request(Request::What::Panel, {}); }

Status Server::status() const {
    const std::lock_guard<std::mutex> guard(statusLock_);
    return status_;
}

// --- the thread ---------------------------------------------------------------------

void Server::run() {
    // While this thread keeps COM, the end of a driver's thread does not unload the driver's
    // DLL. Some have threads of their own that would then run on in memory that is gone.
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    raiseThread();
    aloneSince_ = now();
    drivers();
    while (!quit_.load()) {
        again_ = false;
        takeRequests();
        takeReports();
        pumpSound();
        watchDriver();
        for (std::unique_ptr<Reader>& reader : readers_) serveReader(*reader);
        for (std::unique_ptr<Reader>& reader : readers_) sendTo(*reader);
        publish();
        wait();
    }
    shutDown();
    if (SUCCEEDED(com)) CoUninitialize();
}

void Server::wait() {
    events_.clear();
    events_.push_back(mailbox_->event());
    for (const std::unique_ptr<Reader>& reader : readers_) reader->pipe.addEvents(events_);

    const int64_t time = now();
    int64_t next = time + 60 * kSecond;
    switch (state_) {
        case State::Closed:
            break;
        case State::Open:
            next = goneAt();
            break;
        case State::Opening:
        case State::Waiting:
            next = until_;
            break;
        case State::Closing:
            next = session_->inPanel() ? time + kSecond : until_;
            break;
    }
    for (const Waiter& waiter : waiters_) next = std::min(next, std::max(waiter.until, time + kSecond / 10));
    for (const Waiter& waiter : panelWaiters_) {
        next = std::min(next, std::max(waiter.until, time + kSecond / 10));
    }

    // One millisecond more, so that the time has really come after the wait.
    const int64_t left = std::clamp<int64_t>((next - time) / kMillisecond + 1, 1, 60'000);
    WaitForMultipleObjects(static_cast<DWORD>(events_.size()), events_.data(), FALSE,
                           again_ ? 0 : static_cast<DWORD>(left));
}

void Server::shutDown() {
    pumpSound();
    logHoles();
    if (!target_.empty()) closedDriver_ = target_;
    why_ = "quit";
    sayToJoined(sayClosed({}, closedDriver_, why_));
    if (session_) session_->askClose();

    // The last words, for those who read them.
    const int64_t until = now() + kGoodbye;
    for (;;) {
        events_.clear();
        for (std::unique_ptr<Reader>& reader : readers_) {
            if (!reader->pipe.connected() || reader->pipe.poll() == PipeEnd::Event::Left) continue;
            sendTo(*reader);
            if (reader->pipe.writing()) reader->pipe.addEvents(events_);
        }
        if (events_.empty() || now() >= until) break;
        WaitForMultipleObjects(static_cast<DWORD>(events_.size()), events_.data(), FALSE, 50);
    }
    for (std::unique_ptr<Reader>& reader : readers_) reader->pipe.close();

    const int64_t closeUntil = now() + kLastClose;
    while (session_ && !session_->ended() && now() < closeUntil) {
        WaitForSingleObject(mailbox_->event(), 50);
    }
    if (session_) hanging_.push_back(std::exchange(session_, nullptr));
    std::erase_if(hanging_, [](const std::shared_ptr<Session>& session) { return session->ended(); });
    for (const std::shared_ptr<Session>& session : hanging_) {
        log("The driver " + inQuotes(session->driver()) + " has never come back.");
    }
    hangs_.store(!hanging_.empty());
}

void Server::takeRequests() {
    std::vector<Request> requests;
    {
        const std::lock_guard<std::mutex> guard(requestLock_);
        requests.swap(requests_);
    }
    for (const Request& request : requests) {
        errorCode_.clear();
        errorText_.clear();
        errorDriver_.clear();
        changed();
        switch (request.what) {
            case Request::What::Show:
                if (target_ != request.driver) {  // the window lets go of the one it shows
                    shown_ = false;
                    forget(0);
                    letGoIfUnneeded();
                }
                askOpen(0, {}, request.driver);
                break;
            case Request::What::Unshow:
                shown_ = false;
                forget(0);
                letGoIfUnneeded();
                break;
            case Request::What::Panel:
                askPanel(0, {});
                break;
        }
    }
}

void Server::takeReports() {
    for (SessionReport& report : mailbox_->take()) {
        if (!session_ || report.session != session_->id()) {
            // A driver that was given up may still report. Nobody waits for it.
            for (const std::shared_ptr<Session>& session : hanging_) {
                if (session->id() == report.session && session->ended()) {
                    log("The driver " + inQuotes(session->driver()) + " has come back after all and is let go.");
                }
            }
            continue;
        }
        switch (report.what) {
            case SessionReport::What::Opened:
                // Otherwise it was told to close in the meantime and does so.
                if (state_ == State::Opening) opened(std::move(report.info));
                break;
            case SessionReport::What::OpenFailed:
                if (state_ == State::Opening) {
                    openFailed(report.inUse ? "in-use" : "failed", report.text);
                } else {
                    sessionGone();
                }
                break;
            case SessionReport::What::Closed:
                sessionGone();
                break;
            case SessionReport::What::Panel:
                answerPanel(true);
                break;
            case SessionReport::What::NoPanel:
                answerPanel(false);
                break;
            case SessionReport::What::Rate:
                if (state_ == State::Open) beginClose("rate");
                break;
            case SessionReport::What::Latency:
                if (state_ == State::Open) {
                    info_.latency = report.latency;  // `status` and whoever joins hear the new one
                    log("The latency is " + std::to_string(info_.latency) + " frames now.");
                    changed();
                }
                break;
        }
    }
}

void Server::watchDriver() {
    const int64_t time = now();
    switch (state_) {
        case State::Closed:
            break;
        case State::Open: {
            // A driver whose settings window is open often asks for a reset while the user is
            // still choosing. It goes on until the window is closed, or until it falls silent.
            if (session_->resetAsked() && !session_->inPanel()) {
                beginClose("reset");
                break;
            }
            if (time >= goneAt()) {
                beginClose(session_->resetAsked() ? "reset" : "gone");
            } else if (holeCount_ > 0 && time >= nextHoleLog_) {
                logHoles();
            }
            break;
        }
        case State::Opening:
            if (time >= until_) giveUp();
            break;
        case State::Closing:
            // An open settings window holds up the driver's thread, but that is the user's time.
            if (session_->inPanel()) {
                until_ = time + milliseconds(options_.answerTime);
            } else if (time >= until_) {
                giveUp();
            }
            break;
        case State::Waiting:
            if (time >= until_) beginOpen();
            break;
    }

    // Those that have waited too long because the driver was still being closed. Who asked at
    // about the time the opening began gets its answer together with the end of that.
    for (size_t i = 0; i < waiters_.size();) {
        const bool soon = state_ == State::Opening && until_ - waiters_[i].until < kSecond;
        if (time < waiters_[i].until || soon) {
            ++i;
            continue;
        }
        const Waiter waiter = std::move(waiters_[i]);
        waiters_.erase(waiters_.begin() + static_cast<std::ptrdiff_t>(i));
        const bool panel = session_ && session_->inPanel();
        fail(waiter.reader, waiter.id, "failed",
             panel ? "The driver's settings window is open. The driver can be opened again when it is closed."
                   : "The driver did not answer in time.");
    }

    for (size_t i = 0; i < panelWaiters_.size();) {
        const bool open = session_ && session_->inPanel();
        const int64_t last = panelWaiters_[i].until - kPanelPatience + milliseconds(options_.answerTime);
        if (time < panelWaiters_[i].until || (!open && time < last)) {
            ++i;
            continue;
        }
        const Waiter waiter = std::move(panelWaiters_[i]);
        panelWaiters_.erase(panelWaiters_.begin() + static_cast<std::ptrdiff_t>(i));
        if (open) {
            say(waiter.reader, sayPanel(waiter.id));
        } else {
            fail(waiter.reader, waiter.id, "failed", "The driver did not answer in time.");
        }
    }
    letGoIfUnneeded();
}

// --- the readers --------------------------------------------------------------------

void Server::serveReader(Reader& reader) {
    const PipeEnd::Event event = reader.pipe.poll();
    if (event == PipeEnd::Event::Came) welcome(reader);
    if (event == PipeEnd::Event::Left || reader.end) {
        dropReader(reader);
        return;
    }
    if (!reader.pipe.connected()) return;

    if (reader.pipe.byteCount() > 0) {
        reader.in.add(reader.pipe.bytes(), reader.pipe.byteCount());
        reader.pipe.taken();
    }
    std::string text;
    for (int count = 0;; ++count) {
        // Who does not read its answers, or asks faster than drivers open, waits. Nothing is
        // read from it meanwhile, so nothing piles up here.
        if (reader.out.textBytes() >= kTextPause || owedTo(reader.id) >= kMostOwed) return;
        if (count == kCommandsPerTurn) {
            again_ = true;
            return;
        }
        const MessageCutter::Got got = reader.in.next(text);
        if (got == MessageCutter::Got::Nothing) break;
        Command command;
        if (got == MessageCutter::Got::Broken || !parseCommand(text, command)) {
            log("Reader " + std::to_string(reader.id) + " sends what makes no sense. Its connection is ended.");
            dropReader(reader);
            return;
        }
        handle(reader, command);
    }
    reader.pipe.read();
}

void Server::sendTo(Reader& reader) {
    if (!reader.pipe.connected()) return;
    if (reader.out.textBytes() > kMostTextWaiting) {
        reader.end = true;
        again_ = true;
        return;
    }
    if (reader.pipe.writing()) return;
    std::vector<uint8_t> bytes;
    if (reader.out.take(bytes)) reader.pipe.write(std::move(bytes));
}

void Server::welcome(Reader& reader) {
    reader.in.clear();
    reader.out.clear();
    reader.id = ++lastReader_;
    reader.joined = false;
    reader.channels.clear();
    reader.set = 0;
    reader.end = false;
    reader.out.text(sayHello(options_.program, options_.version));
    aloneSince_ = 0;
    log("Reader " + std::to_string(reader.id) + " has come.");
    changed();
}

void Server::dropReader(Reader& reader) {
    std::string line = "Reader " + std::to_string(reader.id) + " has left.";
    if (reader.out.dropped() > 0) {
        line += " It was too slow for " + std::to_string(reader.out.dropped()) + " frames.";
    }
    log(line);
    forget(reader.id);
    reader.id = 0;
    reader.joined = false;
    reader.channels.clear();
    reader.out.clear();
    reader.in.clear();
    reader.end = false;
    reader.pipe.drop();
    const bool alone = std::none_of(readers_.begin(), readers_.end(),
                                    [](const std::unique_ptr<Reader>& other) { return other->id != 0; });
    if (alone) aloneSince_ = now();
    letGoIfUnneeded();
    changed();
}

void Server::handle(Reader& reader, const Command& command) {
    switch (command.what) {
        case Command::Do::Bad:
            fail(reader.id, command.id, "bad-command", command.problem);
            break;
        case Command::Do::List:
            say(reader.id, sayList(command.id, drivers().names));
            break;
        case Command::Do::Open:
            askOpen(reader.id, command.id, command.driver);
            break;
        case Command::Do::Listen:
            askListen(reader, command);
            break;
        case Command::Do::Panel:
            askPanel(reader.id, command.id);
            break;
        case Command::Do::Reopen:
            askReopen(reader, command.id);
            break;
        case Command::Do::Close:
            askClose(reader, command.id);
            break;
        case Command::Do::Status:
            say(reader.id, state_ == State::Open ? sayOpened(command.id, info_, stream_)
                                                 : sayClosed(command.id, closedDriver_, why_));
            break;
    }
}

void Server::askOpen(uint64_t reader, const std::string& id, const std::string& driver) {
    const std::vector<std::string>& known = drivers().names;
    if (std::find(known.begin(), known.end(), driver) == known.end()) {
        fail(reader, id, "unknown-driver", "No driver of this name is installed.");
        return;
    }
    if (!target_.empty() && target_ != driver) {
        fail(reader, id, "other-driver", "Another driver is open. Only one can be open at a time.", target_);
        return;
    }
    target_ = driver;
    if (state_ == State::Open) {
        join(reader, id);
        return;
    }
    waiters_.push_back({reader, id, now() + milliseconds(options_.answerTime)});
    // While it is being opened or closed the answer comes with the end of that.
    if (state_ == State::Closed || state_ == State::Waiting) beginOpen();
}

void Server::join(uint64_t reader, const std::string& id) {
    if (reader == 0) {
        shown_ = true;
    } else if (Reader* joining = find(reader)) {
        joining->joined = true;
        joining->out.text(sayOpened(id, info_, stream_));
    }
    changed();
}

void Server::askReopen(Reader& reader, const std::string& id) {
    if (!reader.joined) {
        fail(reader.id, id, "not-open", "This connection has no driver open.");
        return;
    }
    if (state_ == State::Open && session_->inPanel()) {
        fail(reader.id, id, "failed", "The driver's settings window is open. Close it first.");
        return;
    }
    waiters_.push_back({reader.id, id, now() + milliseconds(options_.answerTime)});
    if (state_ == State::Open) {
        beginClose("reopen");
    } else if (state_ == State::Closed || state_ == State::Waiting) {
        beginOpen();
    }
}

void Server::askPanel(uint64_t reader, const std::string& id) {
    const Reader* asking = find(reader);
    const bool may = asking ? asking->joined : shown_;
    if (!may || state_ != State::Open) {
        fail(reader, id, "not-open", "The driver is not open.");
        return;
    }
    if (session_->inPanel()) {
        say(reader, sayPanel(id));
        return;
    }
    panelWaiters_.push_back({reader, id, now() + kPanelPatience});
    session_->askPanel();
}

void Server::askListen(Reader& reader, const Command& command) {
    if (!reader.joined) {
        fail(reader.id, command.id, "not-open", "This connection has no driver open.");
        return;
    }
    const auto inputs = static_cast<uint32_t>(info_.channels.size());
    std::vector<uint32_t> channels = command.channels;
    if (command.all) {
        for (uint32_t i = 0; i < inputs; ++i) channels.push_back(i);
    }
    for (const uint32_t channel : channels) {
        if (channel >= inputs) {
            fail(reader.id, command.id, "bad-command",
                 "There is no channel " + std::to_string(channel) + ". The driver has " + std::to_string(inputs) +
                     ", and the first one is 0.");
            return;
        }
    }
    // Stays until the next `listen`, whatever happens to the driver.
    reader.channels = std::move(channels);
    ++reader.set;
    say(reader.id, sayListening(command.id, reader.set, reader.channels));
}

void Server::askClose(Reader& reader, const std::string& id) {
    reader.joined = false;
    for (const std::vector<Waiter>* list : {&waiters_, &panelWaiters_}) {
        for (const Waiter& waiter : *list) {
            if (waiter.reader == reader.id) {
                fail(reader.id, waiter.id, "not-open", "The driver was closed again before that.");
            }
        }
    }
    forget(reader.id);
    say(reader.id, sayLeft(id));
    const bool last = state_ == State::Open && !needed();
    letGoIfUnneeded();
    // The one that left last hears that the driver is being closed.
    if (last) say(reader.id, sayClosed({}, closedDriver_, why_));
    changed();
}

// --- the driver ---------------------------------------------------------------------

bool Server::anyJoined() const {
    return std::any_of(readers_.begin(), readers_.end(),
                       [](const std::unique_ptr<Reader>& reader) { return reader->joined; });
}

bool Server::needed() const { return shown_ || !waiters_.empty() || anyJoined(); }

// Opens target_. No session is there now.
void Server::beginOpen() {
    std::erase_if(hanging_, [](const std::shared_ptr<Session>& session) { return session->ended(); });
    // A driver that hangs is not loaded a second time: it would hang again, or worse, since few
    // are made to run twice in one program. When it comes back its thread lets it go, and the
    // next try finds it free.
    for (const std::shared_ptr<Session>& session : hanging_) {
        if (session->driver() == target_) {
            openFailed("failed", "The driver still does not answer since it was opened the last time.");
            return;
        }
    }
    if (lastFailure_.empty() || !waiters_.empty()) log("Opening " + inQuotes(target_) + ".");
    session_ = Session::start(++lastSession_, target_,
                              SessionTools{options_.source, mailbox_, options_.log, options_.note});
    if (!session_) {
        openFailed("failed", "There is no room to open a driver. Too many of them do not answer.");
        return;
    }
    state_ = State::Opening;
    until_ = now() + milliseconds(options_.answerTime);
    changed();
}

void Server::opened(DriverInfo info) {
    state_ = State::Open;
    openedAt_ = now();
    ++stream_;
    info_ = std::move(info);
    first_ = 0;
    nextIndex_ = 0;
    holes_.start(info_.frames, info_.rate);
    planes_.assign(info_.channels.size() * info_.frames, 0.0f);
    wanted_.assign(info_.channels.size(), 0);
    levels_ = std::make_shared<Levels>(info_.channels.size());
    lastFailure_.clear();
    log(inQuotes(info_.driver) + " is open: " + json::number(info_.rate) + " Hz, buffer " +
        std::to_string(info_.frames) + ", latency " + std::to_string(info_.latency) + ", " +
        std::to_string(info_.channels.size()) + " inputs, " + sampleTypes(info_.channels) + ", stream " +
        std::to_string(stream_) + ".");
    changed();

    const std::vector<Waiter> waiting = std::exchange(waiters_, {});
    const std::string news = sayOpened({}, info_, stream_);
    for (std::unique_ptr<Reader>& reader : readers_) {
        const bool asked = std::any_of(waiting.begin(), waiting.end(),
                                       [&](const Waiter& waiter) { return waiter.reader == reader->id; });
        if (reader->joined && !asked) reader->out.text(news);
    }
    for (const Waiter& waiter : waiting) join(waiter.reader, waiter.id);
}

void Server::openFailed(const std::string& code, const std::string& text) {
    session_.reset();
    state_ = State::Closed;
    changed();
    const std::string failure = inQuotes(target_) + " could not be opened, " + code + ": " + text;
    if (failure != lastFailure_ || !waiters_.empty()) log(failure);
    lastFailure_ = failure;
    const std::vector<Waiter> waiting = std::exchange(waiters_, {});
    for (const Waiter& waiter : waiting) fail(waiter.reader, waiter.id, code, text);

    if (!anyJoined() && !shown_) {
        target_.clear();
        return;
    }
    // Others had it open before. For them it is gone now, and is tried again.
    if (why_ != "gone") {
        why_ = "gone";
        closedDriver_ = target_;
        sayToJoined(sayClosed({}, closedDriver_, why_));
    }
    tryLater();
}

void Server::beginClose(const char* why) {
    pumpSound();
    logHoles();
    log(inQuotes(session_->driver()) + " is being closed: " + why + ".");
    why_ = why;
    closedDriver_ = session_->driver();
    sayToJoined(sayClosed({}, closedDriver_, why_));
    const std::vector<Waiter> waiting = std::exchange(panelWaiters_, {});
    for (const Waiter& waiter : waiting) {
        fail(waiter.reader, waiter.id, "not-open", "The driver was closed before that.");
    }
    session_->askClose();
    state_ = State::Closing;
    until_ = now() + milliseconds(options_.answerTime);
    changed();
}

// The driver is let go, or was given up.
void Server::sessionGone() {
    if (session_) log(inQuotes(session_->driver()) + " is closed.");
    session_.reset();
    state_ = State::Closed;
    changed();
    if (!needed()) {
        target_.clear();
        return;
    }
    if (waiters_.empty()) {
        if (why_ == "gone") {
            tryLater();
            return;
        }
        const int64_t time = now();
        while (!selfOpened_.empty() && time - selfOpened_.front() > kSelfOpenedSpan) selfOpened_.pop_front();
        if (selfOpened_.size() >= kMostSelfOpened) {
            tryLater();
            return;
        }
        selfOpened_.push_back(time);
    }
    beginOpen();
}

void Server::giveUp() {
    const bool opening = state_ == State::Opening;
    session_->askClose();
    if (!opening) log(inQuotes(session_->driver()) + " does not answer while it is being closed. It is given up.");
    hanging_.push_back(std::exchange(session_, nullptr));
    if (opening) {
        openFailed("failed", "The driver did not answer in " +
                                 std::to_string((options_.answerTime + 500) / 1000) + " seconds.");
    } else {
        sessionGone();
    }
}

void Server::tryLater() {
    state_ = State::Waiting;
    until_ = now() + milliseconds(options_.retryTime);
    changed();
}

// When the open driver counts as gone, unless it calls before. Eight buffers may be missing
// also when they are so long that this takes more than the usual time.
int64_t Server::goneAt() const {
    const auto buffers = static_cast<int64_t>(8.0 * info_.frames / info_.rate * kSecond);
    return std::max(session_->lastCall(), openedAt_) + std::max(milliseconds(options_.silenceTime), buffers);
}

void Server::letGoIfUnneeded() {
    if (needed()) return;
    switch (state_) {
        case State::Closed:
        case State::Closing:
            break;
        case State::Waiting:
            state_ = State::Closed;
            changed();
            break;
        case State::Opening:
            session_->askClose();
            state_ = State::Closing;
            until_ = now() + milliseconds(options_.answerTime);
            changed();
            break;
        case State::Open:
            beginClose("left");
            break;
    }
    if (!target_.empty()) changed();
    target_.clear();  // the next one may choose another driver
}

// --- sound --------------------------------------------------------------------------

void Server::pumpSound() {
    if (state_ != State::Open) return;
    BlockRing& ring = session_->ring();
    BlockRing::Slot slot;
    while (ring.toRead(slot)) {
        handOn(slot);
        ring.readDone();
    }
}

void Server::handOn(const BlockRing::Slot& slot) {
    const BlockHead& head = *slot.head;
    const uint32_t frames = info_.frames;
    const size_t inputs = info_.channels.size();

    HoleFinder::Block block;
    block.time = head.time;
    block.hasPosition = head.hasPosition;
    block.position = head.position;
    block.warned = head.warned;
    block.skipped = head.index - nextIndex_;  // the driver called, but the ring was full
    nextIndex_ = head.index + 1;
    const uint64_t missing = block.skipped * frames + holes_.next(block);
    first_ += missing;
    if (missing > 0) {
        ++holeCount_;
        holeFrames_ += missing;
    }

    std::fill(wanted_.begin(), wanted_.end(), static_cast<uint8_t>(shown_ ? 1 : 0));
    for (std::unique_ptr<Reader>& reader : readers_) {
        if (!reader->listens()) continue;
        if (missing > 0) reader->out.lostByCard(missing);
        for (const uint32_t channel : reader->channels) {
            if (channel < inputs) wanted_[channel] = 1;
        }
    }
    for (size_t c = 0; c < inputs; ++c) {
        if (!wanted_[c]) continue;
        const ASIOSampleType type = info_.channels[c].supported ? info_.channels[c].type : ASIOSTLastEntry;
        toFloat(type, slot.bytes + session_->offset(c), planes_.data() + c * frames, frames);
    }
    if (shown_) measure();

    const auto most = static_cast<uint64_t>(info_.rate / 2);
    for (std::unique_ptr<Reader>& reader : readers_) {
        if (!reader->listens()) continue;
        const size_t channels = reader->channels.size();
        SoundHead sound;
        sound.stream = stream_;
        sound.frames = frames;
        sound.channels = static_cast<uint32_t>(channels);
        sound.set = reader->set;
        sound.first = first_;
        sound.time = head.time;
        std::vector<uint8_t> message = soundMessage(sound);
        uint8_t* samples = message.data() + kHeadBytes + kSoundHeadBytes;
        for (size_t c = 0; c < channels; ++c) {
            const size_t channel = reader->channels[c];
            // Opened again with fewer inputs: the choice stays as it was agreed, with silence.
            if (channel >= inputs) continue;
            const float* from = planes_.data() + channel * frames;
            uint8_t* to = samples + c * sizeof(float);
            for (uint32_t i = 0; i < frames; ++i) {
                std::memcpy(to, from + i, sizeof(float));
                to += channels * sizeof(float);
            }
        }
        reader->out.sound(std::move(message), frames, most);
    }
    first_ += frames;
}

void Server::measure() {
    const size_t frames = info_.frames;
    for (size_t c = 0; c < info_.channels.size(); ++c) {
        const float* samples = planes_.data() + c * frames;
        float peak = 0;
        for (size_t i = 0; i < frames; ++i) {
            const float size = std::fabs(samples[i]);
            if (size > peak) peak = size;  // never true for what is no number
        }
        std::atomic<float>& loudest = levels_->peaks[c];
        float known = loudest.load(std::memory_order_relaxed);
        while (known < peak && !loudest.compare_exchange_weak(known, peak, std::memory_order_relaxed)) {
        }
    }
}

// --- answers ------------------------------------------------------------------------

Server::Reader* Server::find(uint64_t id) {
    if (id == 0) return nullptr;
    for (std::unique_ptr<Reader>& reader : readers_) {
        if (reader->id == id) return reader.get();
    }
    return nullptr;
}

void Server::say(uint64_t reader, const std::string& json) {
    if (Reader* to = find(reader)) to->out.text(json);
}

void Server::fail(uint64_t reader, const std::string& id, const std::string& code, const std::string& text,
                  const std::string& otherDriver) {
    // What a reader does wrong it hears itself. What concerns drivers is for the log too.
    if (code == "unknown-driver" || code == "other-driver" || code == "no-panel") {
        log((reader != 0 ? "Reader " + std::to_string(reader) : std::string("The window")) + " got the answer " +
            code + ".");
    }
    if (reader != 0) {
        say(reader, sayError(id, code, text, otherDriver));
        return;
    }
    errorCode_ = code;
    errorText_ = text;
    errorDriver_ = otherDriver;
    changed();
}

void Server::sayToJoined(const std::string& json) {
    for (std::unique_ptr<Reader>& reader : readers_) {
        if (reader->joined) reader->out.text(json);
    }
}

void Server::answerPanel(bool shown) {
    const std::vector<Waiter> waiting = std::exchange(panelWaiters_, {});
    for (const Waiter& waiter : waiting) {
        if (shown) {
            say(waiter.reader, sayPanel(waiter.id));
        } else {
            fail(waiter.reader, waiter.id, "no-panel", "This driver has no settings window.");
        }
    }
}

size_t Server::owedTo(uint64_t reader) const {
    size_t count = 0;
    for (const Waiter& waiter : waiters_) count += waiter.reader == reader ? 1 : 0;
    for (const Waiter& waiter : panelWaiters_) count += waiter.reader == reader ? 1 : 0;
    return count;
}

void Server::forget(uint64_t reader) {
    const auto its = [reader](const Waiter& waiter) { return waiter.reader == reader; };
    std::erase_if(waiters_, its);
    std::erase_if(panelWaiters_, its);
}

void Server::log(const std::string& line) {
    if (options_.log) options_.log->add(line);
}

void Server::logHoles() {
    if (holeCount_ == 0) return;
    log(std::to_string(holeCount_) + (holeCount_ == 1 ? " hole" : " holes") + " in the sound of the card, " +
        std::to_string(holeFrames_) + " frames.");
    holeCount_ = 0;
    holeFrames_ = 0;
    nextHoleLog_ = now() + kHoleLogSpan;
}

const DriverList& Server::drivers() {
    // Kept for a second, so that a reader that asks without end does not read the registry without end.
    const int64_t time = now();
    if (time >= driversUntil_) {
        DriverList list = options_.source->list();
        driversUntil_ = time + kSecond;
        if (!listed_ || list.names != drivers_.names || list.leftOut != drivers_.leftOut) {
            listed_ = true;
            log("Drivers installed: " + std::to_string(list.names.size()) + ".");
            for (const std::string& name : list.names) log("  " + inQuotes(name));
            for (const std::string& line : list.leftOut) log("  Left out: " + line + ".");
        }
        drivers_ = std::move(list);
    }
    return drivers_;
}

void Server::publish() {
    if (!changed_) return;
    changed_ = false;
    Status status;
    status.driver = state_;
    status.name = target_;
    if (state_ == State::Open) {
        status.info = info_;
        status.levels = levels_;
    }
    status.shown = shown_;
    for (const std::unique_ptr<Reader>& reader : readers_) {
        if (reader->id != 0) ++status.readers;
        if (reader->joined) ++status.using_;
    }
    status.aloneSince = aloneSince_;
    status.errorCode = errorCode_;
    status.errorText = errorText_;
    status.errorDriver = errorDriver_;
    {
        const std::lock_guard<std::mutex> guard(statusLock_);
        status_ = std::move(status);
    }
    if (options_.changed) options_.changed();
}

}  // namespace core
