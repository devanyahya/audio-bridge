// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "core/session.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <exception>
#include <new>
#include <system_error>
#include <thread>
#include <utility>

#include "core/clock.h"
#include "core/convert.h"
#include "core/front.h"
#include "core/message.h"
#include "core/text.h"

namespace core {

// The callbacks.
//
// A driver calls plain functions that carry no hint of who opened it. A driver that hung
// and was given up may still call when the next one is open already. So every session has a
// set of functions of its own, and a late call finds its own session or none.

namespace {

constexpr int kPlaces = 8;

struct Place {
    std::atomic<bool> taken{false};
    std::atomic<Session*> session{nullptr};
    std::atomic<int> inside{0};
};

Place places[kPlaces];

// Keeps the session alive while a callback uses it: leavePlace() waits for `inside`.
class Visit {
public:
    explicit Visit(Place& place) noexcept : place_(place) {
        place_.inside.fetch_add(1);
        session = place_.session.load();
    }
    ~Visit() { place_.inside.fetch_sub(1); }
    Visit(const Visit&) = delete;
    Visit& operator=(const Visit&) = delete;

    Session* session = nullptr;

private:
    Place& place_;
};

template <size_t N>
struct Callbacks {
    static void bufferSwitch(ASIOInt32 half, ASIOBool) {
        const Visit visit(places[N]);
        if (visit.session) visit.session->onBuffer(half, nullptr);
    }
    static ASIOTime* bufferSwitchTimeInfo(ASIOTime* time, ASIOInt32 half, ASIOBool) {
        const Visit visit(places[N]);
        if (visit.session) visit.session->onBuffer(half, time);
        return nullptr;
    }
    static void rateDidChange(ASIOSampleRate rate) {
        const Visit visit(places[N]);
        if (visit.session) visit.session->onRate(rate);
    }
    static ASIOInt32 message(ASIOInt32 selector, ASIOInt32 value, void*, double*) {
        const Visit visit(places[N]);
        return visit.session ? visit.session->onMessage(selector, value) : 0;
    }
};

template <size_t... N>
std::array<ASIOCallbacks, sizeof...(N)> allCallbacks(std::index_sequence<N...>) {
    return {{ASIOCallbacks{&Callbacks<N>::bufferSwitch, &Callbacks<N>::rateDidChange, &Callbacks<N>::message,
                           &Callbacks<N>::bufferSwitchTimeInfo}...}};
}

std::array<ASIOCallbacks, kPlaces> callbacks = allCallbacks(std::make_index_sequence<kPlaces>{});

int takePlace() noexcept {
    // Goes round, so that the place just left stays empty as long as possible.
    static std::atomic<unsigned> next{0};
    for (int i = 0; i < kPlaces; ++i) {
        const int place = static_cast<int>(next.fetch_add(1) % kPlaces);
        bool free = false;
        if (places[place].taken.compare_exchange_strong(free, true)) return place;
    }
    return -1;
}

// Until every call that is in the session has left it.
void waitForCalls(int place) noexcept {
    while (places[place].inside.load() != 0) Sleep(1);
}

// After this no callback reaches the session any more.
void leavePlace(int place) noexcept {
    places[place].session.store(nullptr);
    waitForCalls(place);
}

HWND makeHiddenWindow() {
    // A real window, not a message-only one: drivers use it as the owner of their dialogs.
    static const wchar_t kClass[] = L"core.driver";
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof windowClass;
    windowClass.lpfnWndProc = DefWindowProcW;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.lpszClassName = kClass;
    RegisterClassExW(&windowClass);  // fails when it is there already, which is as good
    return CreateWindowExW(0, kClass, L"", WS_OVERLAPPEDWINDOW, 0, 0, 0, 0, nullptr, nullptr,
                           windowClass.hInstance, nullptr);
}

// 0.05 percent. A driver that measures its clock wavers less; the closest two rates that
// are really different lie 0.1 percent apart.
bool otherRate(double a, double b) noexcept { return std::abs(a - b) > 0.0005 * b; }

const char* errorName(ASIOError error) noexcept {
    switch (error) {
        case ASE_NotPresent: return "the hardware is not there or not available";
        case ASE_HWMalfunction: return "the hardware does not work";
        case ASE_InvalidParameter: return "a value is not allowed";
        case ASE_InvalidMode: return "the hardware is in another mode";
        case ASE_SPNotAdvancing: return "the hardware does not run";
        case ASE_NoClock: return "there is no clock";
        case ASE_NoMemory: return "there is not enough memory";
        default: return "an error without a name";
    }
}

std::string failedStep(const char* step, ASIOError error) {
    return std::string(step) + ": " + errorName(error) + " (" + std::to_string(error) + ").";
}

uint64_t wholeSamples(const ASIOSamples& samples) noexcept {
    return static_cast<uint64_t>(samples.hi) << 32 | samples.lo;
}

}  // namespace

Mailbox::Mailbox() : event_(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {}

Mailbox::~Mailbox() {
    if (event_) CloseHandle(event_);
}

void Mailbox::post(SessionReport report) {
    {
        const std::lock_guard<std::mutex> guard(lock_);
        reports_.push_back(std::move(report));
    }
    wake();
}

std::vector<SessionReport> Mailbox::take() {
    const std::lock_guard<std::mutex> guard(lock_);
    return std::exchange(reports_, {});
}

std::shared_ptr<Session> Session::start(uint64_t id, std::string driver, bool outputs, SessionTools tools) {
    const int place = takePlace();
    if (place < 0) return nullptr;
    std::shared_ptr<Session> session(new Session(id, std::move(driver), outputs, std::move(tools), place));
    try {
        if (!session->command_) throw std::system_error(std::make_error_code(std::errc::not_enough_memory));
        // The thread holds the session, so nobody has to wait for it.
        std::thread([session] { session->run(); }).detach();
    } catch (const std::system_error&) {
        places[place].taken.store(false);
        return nullptr;
    }
    return session;
}

Session::Session(uint64_t id, std::string driver, bool outputs, SessionTools tools, int place)
    : id_(id),
      driver_(std::move(driver)),
      outputsFirst_(outputs),
      tools_(std::move(tools)),
      place_(place),
      command_(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {}

Session::~Session() {
    if (command_) CloseHandle(command_);
}

void Session::askClose() noexcept {
    closeAsked_.store(true);
    SetEvent(command_);
}

void Session::askPanel() noexcept {
    panelAsked_.store(true);
    SetEvent(command_);
}

void Session::askOutputs() noexcept {
    outputsAsked_.store(true);
    SetEvent(command_);
}

void Session::post(SessionReport::What what) {
    SessionReport report;
    report.session = id_;
    report.what = what;
    tools_.mailbox->post(std::move(report));
}

void Session::postOpened() {
    SessionReport report;
    report.session = id_;
    report.what = SessionReport::What::Opened;
    report.info = info_;
    report.text = whyNoOutputs_;
    report.started = startedAt_;
    tools_.mailbox->post(std::move(report));
}

// For the next start of the program, should this one not end as it should.
void Session::doing(const char* what) {
    if (tools_.note) tools_.note->set(id_, driver_, what);
}

void Session::run() {
    // Settings windows of drivers are rarely made for more than one scaling. For this thread
    // Windows does what it does for older programs; the program's own window is not concerned.
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);

    bool good = false;
    Failure failure;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(com)) {
        failure.text = "COM did not start. " + windowsError(static_cast<uint32_t>(com));
    } else {
        window_ = makeHiddenWindow();
        doing("was being opened");
        if (tools_.log) tools_.log->flush(1000);  // the line about this opening is safe before the driver runs
        try {
            good = loadDriver(failure) && startEitherWay(outputsFirst_, failure);
            if (good) {
                postOpened();
                doing("was open");
                good = serveDriver(failure);
            }
        } catch (const std::exception&) {
            good = false;
            failure = {false, "There is not enough memory."};
        }
        if (good) doing("was being closed");
        stopDriver();
        if (asio_) asio_->Release();
        asio_ = nullptr;
        if (tools_.note) tools_.note->clear(id_);
        if (window_) DestroyWindow(window_);
        CoUninitialize();
    }
    places[place_].taken.store(false);

    SessionReport report;
    report.session = id_;
    report.what = good ? SessionReport::What::Closed : SessionReport::What::OpenFailed;
    report.inUse = failure.inUse;
    report.text = std::move(failure.text);
    ended_.store(true);
    tools_.mailbox->post(std::move(report));
}

// 0 when the driver names none.
double Session::readRate() {
    ASIOSampleRate rate = 0;
    const bool named = asio_->getSampleRate(&rate) == ASE_OK && std::isfinite(rate) && rate > 0;
    return named ? rate : 0;
}

std::string Session::words() {
    // The SDK promises 123 characters. Room for a driver that does not keep to it.
    char text[1024] = {};
    asio_->getErrorMessage(text);
    return fromDriver(text, sizeof text);
}

bool Session::loadDriver(Failure& failure) {
    // Any of these calls may take for ever. After each one: is the driver still wanted?
    const HRESULT made = tools_.source->create(driver_, &asio_);
    if (FAILED(made) || !asio_) {
        asio_ = nullptr;
        failure.text = "The driver could not be loaded: " + windowsError(static_cast<uint32_t>(made));
        return false;
    }
    if (closeAsked_.load()) return false;

    if (!asio_->init(window_)) {
        failure.text = words();
        if (failure.text.empty()) failure.text = "The driver did not start and gave no reason.";
        return false;
    }
    if (closeAsked_.load()) return false;

    // Without this question a driver need not report drop-outs. The answer does not matter.
    asio_->future(kAsioCanReportOverload, nullptr);
    return true;
}

// With the outputs when they are wanted, and with the inputs alone when it does not work so.
bool Session::startEitherWay(bool withOutputs, Failure& failure) {
    whyNoOutputs_.clear();
    if (withOutputs) {
        try {
            if (startDriver(true, failure)) return true;
        } catch (const std::bad_alloc&) {
            failure = {false, "There is not enough memory."};
        }
        stopDriver();
        // Without inputs there is nothing to go back to, and the reason stays what it was.
        if (closeAsked_.load() || inputs_ == 0) return false;
        whyNoOutputs_ = std::exchange(failure, {}).text;
        if (whyNoOutputs_.empty()) whyNoOutputs_ = "no reason given";
    }
    return startDriver(false, failure);
}

// From the channels to the first call of the driver. When it fails, stopDriver() is next.
bool Session::startDriver(bool withOutputs, Failure& failure) {
    std::string& text = failure.text;
    info_ = DriverInfo();
    info_.driver = driver_;

    ASIOInt32 inputs = 0;
    ASIOInt32 outputs = 0;
    ASIOError error = asio_->getChannels(&inputs, &outputs);
    if (error != ASE_OK) {
        text = failedStep("The driver does not name its channels", error);
        return false;
    }
    inputs_ = std::max<ASIOInt32>(inputs, 0);
    outputs = std::clamp<ASIOInt32>(outputs, 0, static_cast<ASIOInt32>(kMostOutputs));
    if (withOutputs && outputs == 0) {
        text = "This card has no outputs.";
        return false;
    }
    if (inputs_ == 0 && !withOutputs) {
        text = "This driver has no inputs.";
        return false;
    }
    if (inputs_ > static_cast<ASIOInt32>(kMostInputs)) {
        text = "This driver has " + std::to_string(inputs_) + " inputs. " + std::to_string(kMostInputs) +
               " is the most this program can open.";
        return false;
    }

    ASIOInt32 smallest = 0;
    ASIOInt32 largest = 0;
    ASIOInt32 preferred = 0;
    ASIOInt32 steps = 0;
    error = asio_->getBufferSize(&smallest, &largest, &preferred, &steps);
    if (error != ASE_OK || preferred <= 0) {
        text = error != ASE_OK ? failedStep("The driver does not name its buffer size", error)
                               : "The driver names no buffer size.";
        return false;
    }
    const uint64_t soundBytes = static_cast<uint64_t>(preferred) * static_cast<uint64_t>(inputs_) * sizeof(float);
    if (soundBytes + kSoundHeadBytes > kMostSound) {
        text = "One buffer of this driver is too large to be handed on.";
        return false;
    }

    // The rate a card has is never changed. Only one that names none at all, as some do until
    // a program has chosen for them, is offered a usual one. A card that waits for an external
    // clock refuses it.
    ASIOSampleRate rate = readRate();
    for (const ASIOSampleRate usual : {48000.0, 44100.0}) {
        if (rate > 0) break;
        if (asio_->canSampleRate(usual) != ASE_OK || asio_->setSampleRate(usual) != ASE_OK) continue;
        rate = readRate();
        if (rate > 0 && tools_.log) {
            tools_.log->add("The card named no rate. It was asked for " + std::to_string(std::lround(usual)) + " Hz.");
        }
    }
    if (!(rate > 0)) {
        text = "The card has no sample rate at the moment. Mostly it waits for an external clock.";
        return false;
    }
    if (closeAsked_.load()) return false;

    // The driver may shorten the way out by one buffer when it is told as soon as the outputs
    // are filled. It wants to hear the question before it names its latencies.
    sayReady_ = withOutputs && asio_->outputReady() == ASE_OK;

    std::vector<ASIOBufferInfo> buffers(static_cast<size_t>(inputs_ + (withOutputs ? outputs : 0)));
    for (size_t i = 0; i < buffers.size(); ++i) {
        const auto number = static_cast<ASIOInt32>(i);
        ASIOBufferInfo& buffer = buffers[i];
        buffer.isInput = number < inputs_ ? ASIOTrue : ASIOFalse;
        buffer.channelNum = number < inputs_ ? number : number - inputs_;
        buffer.buffers[0] = nullptr;
        buffer.buffers[1] = nullptr;
    }
    rate_ = rate;
    frames_ = static_cast<uint32_t>(preferred);
    places[place_].session.store(this);
    error = asio_->createBuffers(buffers.data(), static_cast<ASIOInt32>(buffers.size()), preferred,
                                 &callbacks[static_cast<size_t>(place_)]);
    if (error != ASE_OK) {
        failure.inUse = error != ASE_NoMemory;
        text = words();
        if (text.empty()) text = failedStep("The driver gives no buffers", error);
        return false;
    }
    buffers_ = true;
    if (closeAsked_.load()) return false;

    info_.rate = rate;
    info_.frames = frames_;

    // The latencies are valid only now that the buffers are there.
    ASIOInt32 inputLatency = 0;
    ASIOInt32 outputLatency = 0;
    const bool known = asio_->getLatencies(&inputLatency, &outputLatency) == ASE_OK;
    info_.latency = known && inputLatency >= 0 ? static_cast<uint32_t>(inputLatency) : frames_;

    parts_.clear();
    size_t blockBytes = 0;
    for (ASIOInt32 i = 0; i < inputs_; ++i) {
        Channel channel = describe(i, true);
        Part part;
        part.halves[0] = buffers[static_cast<size_t>(i)].buffers[0];
        part.halves[1] = buffers[static_cast<size_t>(i)].buffers[1];
        part.offset = blockBytes;
        if (part.halves[0] && part.halves[1]) part.bytes = sampleBytes(channel.type) * frames_;
        blockBytes += part.bytes;
        parts_.push_back(part);
        channel.supported = part.bytes > 0;
        info_.channels.push_back(std::move(channel));
    }
    for (ASIOInt32 i = 0; i < outputs; ++i) info_.outputs.push_back(describe(i, false));
    outputs_.reset();
    if (withOutputs) {
        std::vector<Outputs::Channel> channels;
        for (size_t i = 0; i < info_.outputs.size(); ++i) {
            const ASIOBufferInfo& buffer = buffers[static_cast<size_t>(inputs_) + i];
            const Channel& channel = info_.outputs[i];
            // What cannot be written could not be made silent either.
            if (!channel.supported || !buffer.buffers[0] || !buffer.buffers[1]) {
                text = "Output " + std::to_string(i + 1) + " cannot be written, its samples are " +
                       sampleTypeName(channel.type) + ".";
                return false;
            }
            channels.push_back({{buffer.buffers[0], buffer.buffers[1]}, channel.type});
        }
        outputs_ = std::make_unique<Outputs>(std::move(channels), frames_, rate);
        outputsOpen_.store(true);
        info_.playable = true;
        info_.outputLatency = known && outputLatency >= 0 ? static_cast<uint32_t>(outputLatency) : frames_;
    }

    // Half a second of buffers. A very wide card gets fewer, so that the memory stays bounded.
    constexpr size_t kMostRingBytes = size_t{256} * 1024 * 1024;
    size_t slots = static_cast<size_t>(std::clamp(rate / 2 / preferred + 1, 16.0, 4096.0));
    while (slots > 8 && slots * blockBytes > kMostRingBytes) slots /= 2;
    ring_ = std::make_unique<BlockRing>(slots, blockBytes);

    holes_.start(frames_, rate);
    next_ = 0;
    missed_.store(0);
    warned_.store(false);
    startedAt_ = now();
    lastCall_.store(startedAt_);
    running_.store(true);
    error = asio_->start();
    if (error != ASE_OK) {
        running_.store(false);
        failure.inUse = error != ASE_NoMemory;
        text = words();
        if (text.empty()) text = failedStep("The driver does not start", error);
        return false;
    }
    started_ = true;
    return true;
}

// The name and the samples of one channel.
Channel Session::describe(ASIOInt32 number, bool input) {
    ASIOChannelInfo info{};
    info.channel = number;
    info.isInput = input ? ASIOTrue : ASIOFalse;
    info.type = ASIOSTLastEntry;
    Channel channel;
    channel.type = ASIOSTLastEntry;
    if (asio_->getChannelInfo(&info) == ASE_OK) {
        channel.name = fromDriver(info.name, sizeof info.name);
        channel.type = info.type;
    }
    if (channel.name.empty()) channel.name = (input ? "In " : "Out ") + std::to_string(number + 1);
    channel.supported = sampleBytes(channel.type) > 0;
    return channel;
}

// Until the driver is to be closed. False when it does not run any more.
bool Session::serveDriver(Failure& failure) {
    while (!closeAsked_.load()) {
        if (panelAsked_.exchange(false)) {
            showPanel();
            continue;
        }
        if (outputsAsked_.exchange(false)) {
            doing("was being started with its outputs");
            stopDriver();
            if (!startEitherWay(true, failure)) return false;
            postOpened();
            doing("was open");
            continue;
        }
        if (rateAsked_.exchange(false)) checkRate();
        if (latencyAsked_.exchange(false)) checkLatency();

        const DWORD woken =
            MsgWaitForMultipleObjectsEx(1, &command_, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (woken == WAIT_OBJECT_0 + 1) {
            MSG message;
            // Not without end: a driver that floods its own queue must still be closable.
            for (int i = 0; i < 100 && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE); ++i) {
                if (message.message == WM_QUIT) continue;  // some dialog of the driver, not this program
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        } else if (woken != WAIT_OBJECT_0) {
            Sleep(10);
        }
    }
    return true;
}

void Session::stopDriver() {
    if (started_ && outputs_) {
        // Who plays has been told to go down. Without these few buffers it would end in a crack.
        const auto buffers = static_cast<int64_t>(4.0 * frames_ / rate_ * kSecond) + 5 * kMillisecond;
        const int64_t until = now() + std::min(buffers, 300 * kMillisecond);
        while (outputs_->quiet() < 2 && now() < until) Sleep(1);
    }
    // A driver may call until it has stopped. It gets silence from now on. And should the card
    // go round and round in its last buffers, because its driver is gone, it finds silence too.
    running_.store(false);
    silence(0);
    silence(1);
    if (started_) asio_->stop();
    started_ = false;
    // Nobody may be writing into the buffers when they go.
    outputsOpen_.store(false);
    waitForCalls(place_);
    if (buffers_) asio_->disposeBuffers();
    buffers_ = false;
    leavePlace(place_);
}

void Session::showPanel() {
    // Many drivers return only when their window is closed again. Until then this thread
    // does nothing else; the sound goes on, it comes on a thread of the driver.
    inPanel_.store(true);
    bringNextWindowForward();
    const ASIOError result = asio_->controlPanel();
    inPanel_.store(false);
    post(result == ASE_NotPresent ? SessionReport::What::NoPanel : SessionReport::What::Panel);
}

void Session::checkRate() {
    const double rate = readRate();
    if (rate > 0 && otherRate(rate, rate_)) post(SessionReport::What::Rate);
}

void Session::checkLatency() {
    ASIOInt32 inputLatency = 0;
    ASIOInt32 outputLatency = 0;
    if (asio_->getLatencies(&inputLatency, &outputLatency) != ASE_OK || inputLatency < 0) return;
    SessionReport report;
    report.session = id_;
    report.what = SessionReport::What::Latency;
    report.latency = static_cast<uint32_t>(inputLatency);
    report.outputLatency = static_cast<uint32_t>(std::max<ASIOInt32>(outputLatency, 0));
    tools_.mailbox->post(std::move(report));
}

// From here on: threads of the driver. No memory is taken, no lock, nothing is written
// but the ring, the output buffers and a few flags. Setting an event is the only call into
// Windows that wakes.

void Session::silence(size_t half) noexcept {
    if (outputsOpen_.load()) outputs_->silence(half);
}

void Session::onBuffer(ASIOInt32 which, const ASIOTime* time) noexcept {
    const int64_t at = now();
    const size_t half = which & 1;
    if (!running_.load()) {
        silence(half);
        return;
    }
    lastCall_.store(at, std::memory_order_relaxed);

    int other = -1;
    if (!busy_.compare_exchange_strong(other, static_cast<int>(half))) {
        // Called twice at once: this one is lost. Its half would sound a second time as it is.
        if (other != static_cast<int>(half)) silence(half);
        missed_.fetch_add(1);
        return;
    }

    uint64_t position = 0;
    bool hasPosition = false;
    if (time) {
        const ASIOUInt32 flags = time->timeInfo.flags;
        if (flags & kSamplePositionValid) {
            const ASIOSamples samples = time->timeInfo.samplePosition;
            position = wholeSamples(samples);
            hasPosition = true;
        }
        if ((flags & kSampleRateChanged) && (flags & kSampleRateValid)) onRate(time->timeInfo.sampleRate);
    } else {
        ASIOSamples samples{};
        ASIOTimeStamp stamp{};
        if (asio_->getSamplePosition(&samples, &stamp) == ASE_OK) {
            position = wholeSamples(samples);
            hasPosition = true;
        }
    }

    // Inputs and outputs have the same numbers, so a hole counts for both.
    HoleFinder::Block block;
    block.time = at;
    block.hasPosition = hasPosition;
    block.position = position;
    block.warned = warned_.exchange(false);
    block.skipped = missed_.exchange(0);
    const uint64_t first = next_ + block.skipped * frames_ + holes_.next(block);
    next_ = first + frames_;

    if (outputsOpen_.load()) {
        outputs_->fill(half, first);
        if (sayReady_) asio_->outputReady();
    }

    BlockRing::Slot slot;
    if (ring_->toWrite(slot)) {
        slot.head->first = first;
        slot.head->time = at;
        for (const Part& part : parts_) {
            if (part.bytes > 0) std::memcpy(slot.bytes + part.offset, part.halves[half], part.bytes);
        }
        ring_->written();
    }
    busy_.store(-1, std::memory_order_release);
    tools_.mailbox->wake();
}

void Session::onRate(ASIOSampleRate rate) noexcept {
    // 0 means that the clock is lost; the card then falls silent or comes back by itself.
    // Some drivers call this for the rate they have already. The driver's thread asks again.
    if (!(rate > 0) || !otherRate(rate, rate_)) return;
    rateAsked_.store(true);
    SetEvent(command_);
}

ASIOInt32 Session::onMessage(ASIOInt32 selector, ASIOInt32 value) noexcept {
    switch (selector) {
        case kAsioSelectorSupported:
            switch (value) {
                case kAsioSelectorSupported:
                case kAsioEngineVersion:
                case kAsioResetRequest:
                case kAsioResyncRequest:
                case kAsioLatenciesChanged:
                case kAsioSupportsTimeInfo:
                case kAsioOverload:
                    return 1;
                default:
                    return 0;
            }
        case kAsioEngineVersion:
            return 2;
        case kAsioResetRequest:
            // Only remembered. The driver is closed on its own thread, never inside this call.
            resetAsked_.store(true);
            tools_.mailbox->wake();
            return 1;
        case kAsioResyncRequest:
        case kAsioOverload:
            warned_.store(true);
            return 1;
        case kAsioLatenciesChanged:
            latencyAsked_.store(true);
            SetEvent(command_);
            return 1;
        case kAsioSupportsTimeInfo:
            return 1;
        default:
            return 0;
    }
}

}  // namespace core
