// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "core/session.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <exception>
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

// After this no callback reaches the session any more.
void leavePlace(int place) noexcept {
    places[place].session.store(nullptr);
    while (places[place].inside.load() != 0) Sleep(1);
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

std::shared_ptr<Session> Session::start(uint64_t id, std::string driver, SessionTools tools) {
    const int place = takePlace();
    if (place < 0) return nullptr;
    std::shared_ptr<Session> session(new Session(id, std::move(driver), std::move(tools), place));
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

Session::Session(uint64_t id, std::string driver, SessionTools tools, int place)
    : id_(id),
      driver_(std::move(driver)),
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

void Session::post(SessionReport::What what) {
    SessionReport report;
    report.session = id_;
    report.what = what;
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

    bool opened = false;
    bool inUse = false;
    std::string text;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(com)) {
        text = "COM did not start. " + windowsError(static_cast<uint32_t>(com));
    } else {
        window_ = makeHiddenWindow();
        doing("was being opened");
        if (tools_.log) tools_.log->flush(1000);  // the line about this opening is safe before the driver runs
        try {
            opened = openDriver(inUse, text);
        } catch (const std::exception&) {
            text = "There is not enough memory.";
        }
        if (opened) {
            SessionReport report;
            report.session = id_;
            report.what = SessionReport::What::Opened;
            report.info = info_;
            tools_.mailbox->post(std::move(report));
            doing("was open");
            serveDriver();
            doing("was being closed");
        }
        closeDriver();
        if (tools_.note) tools_.note->clear(id_);
        if (window_) DestroyWindow(window_);
        CoUninitialize();
    }
    places[place_].taken.store(false);

    SessionReport report;
    report.session = id_;
    report.what = opened ? SessionReport::What::Closed : SessionReport::What::OpenFailed;
    report.inUse = inUse;
    report.text = std::move(text);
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

bool Session::openDriver(bool& inUse, std::string& text) {
    // Any of these calls may take for ever. After each one: is the driver still wanted?
    const HRESULT made = tools_.source->create(driver_, &asio_);
    if (FAILED(made) || !asio_) {
        asio_ = nullptr;
        text = "The driver could not be loaded: " + windowsError(static_cast<uint32_t>(made));
        return false;
    }
    if (closeAsked_.load()) return false;

    if (!asio_->init(window_)) {
        text = words();
        if (text.empty()) text = "The driver did not start and gave no reason.";
        return false;
    }
    if (closeAsked_.load()) return false;

    // Without this question a driver need not report drop-outs. The answer does not matter.
    asio_->future(kAsioCanReportOverload, nullptr);

    ASIOInt32 inputs = 0;
    ASIOInt32 outputs = 0;
    ASIOError error = asio_->getChannels(&inputs, &outputs);
    if (error != ASE_OK) {
        text = failedStep("The driver does not name its channels", error);
        return false;
    }
    if (inputs <= 0) {
        text = "This driver has no inputs.";
        return false;
    }
    if (inputs > static_cast<ASIOInt32>(kMostInputs)) {
        text = "This driver has " + std::to_string(inputs) + " inputs. " + std::to_string(kMostInputs) +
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
    const uint64_t soundBytes = static_cast<uint64_t>(preferred) * static_cast<uint64_t>(inputs) * sizeof(float);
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

    std::vector<ASIOBufferInfo> buffers(static_cast<size_t>(inputs));
    for (ASIOInt32 i = 0; i < inputs; ++i) {
        ASIOBufferInfo& buffer = buffers[static_cast<size_t>(i)];
        buffer.isInput = ASIOTrue;
        buffer.channelNum = i;
        buffer.buffers[0] = nullptr;
        buffer.buffers[1] = nullptr;
    }
    rate_ = rate;
    places[place_].session.store(this);
    error = asio_->createBuffers(buffers.data(), inputs, preferred, &callbacks[static_cast<size_t>(place_)]);
    if (error != ASE_OK) {
        inUse = error != ASE_NoMemory;
        text = words();
        if (text.empty()) text = failedStep("The driver gives no buffers", error);
        return false;
    }
    buffers_ = true;
    if (closeAsked_.load()) return false;

    info_.driver = driver_;
    info_.rate = rate;
    info_.frames = static_cast<uint32_t>(preferred);

    // The latencies are valid only now that the buffers are there.
    ASIOInt32 inputLatency = 0;
    ASIOInt32 outputLatency = 0;
    const bool known = asio_->getLatencies(&inputLatency, &outputLatency) == ASE_OK && inputLatency >= 0;
    info_.latency = known ? static_cast<uint32_t>(inputLatency) : info_.frames;

    parts_.resize(static_cast<size_t>(inputs));
    size_t blockBytes = 0;
    for (ASIOInt32 i = 0; i < inputs; ++i) {
        ASIOChannelInfo info{};
        info.channel = i;
        info.isInput = ASIOTrue;
        info.type = ASIOSTLastEntry;
        const bool described = asio_->getChannelInfo(&info) == ASE_OK;

        const ASIOBufferInfo& buffer = buffers[static_cast<size_t>(i)];
        Part& part = parts_[static_cast<size_t>(i)];
        part.halves[0] = buffer.buffers[0];
        part.halves[1] = buffer.buffers[1];
        part.offset = blockBytes;
        if (described && part.halves[0] && part.halves[1]) {
            part.bytes = sampleBytes(info.type) * info_.frames;
        }
        blockBytes += part.bytes;

        Channel channel;
        if (described) channel.name = fromDriver(info.name, sizeof info.name);
        if (channel.name.empty()) channel.name = "In " + std::to_string(i + 1);
        channel.type = info.type;
        channel.supported = part.bytes > 0;
        info_.channels.push_back(std::move(channel));
    }

    // Half a second of buffers. A very wide card gets fewer, so that the memory stays bounded.
    constexpr size_t kMostRingBytes = size_t{256} * 1024 * 1024;
    size_t slots = static_cast<size_t>(std::clamp(rate / 2 / preferred + 1, 16.0, 4096.0));
    while (slots > 8 && slots * blockBytes > kMostRingBytes) slots /= 2;
    ring_ = std::make_unique<BlockRing>(slots, blockBytes);

    lastCall_.store(now());
    running_.store(true);
    error = asio_->start();
    if (error != ASE_OK) {
        running_.store(false);
        inUse = error != ASE_NoMemory;
        text = words();
        if (text.empty()) text = failedStep("The driver does not start", error);
        return false;
    }
    started_ = true;
    return true;
}

void Session::serveDriver() {
    while (!closeAsked_.load()) {
        if (panelAsked_.exchange(false)) {
            showPanel();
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
}

void Session::closeDriver() {
    if (asio_) {
        running_.store(false);
        if (started_) asio_->stop();
        if (buffers_) asio_->disposeBuffers();
    }
    leavePlace(place_);
    if (asio_) {
        asio_->Release();
        asio_ = nullptr;
    }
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
    tools_.mailbox->post(std::move(report));
}

// From here on: threads of the driver. No memory is taken, no lock, nothing is written
// but the ring and a few flags. Setting an event is the only call into Windows that wakes.

void Session::onBuffer(ASIOInt32 half, const ASIOTime* time) noexcept {
    const int64_t at = now();
    if (!running_.load(std::memory_order_acquire)) return;
    lastCall_.store(at, std::memory_order_relaxed);

    const uint64_t index = calls_.fetch_add(1);
    if (busy_.exchange(true, std::memory_order_acquire)) return;  // called twice at once: this one is lost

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

    BlockRing::Slot slot;
    if (ring_->toWrite(slot)) {
        slot.head->index = index;
        slot.head->time = at;
        slot.head->position = position;
        slot.head->hasPosition = hasPosition;
        slot.head->warned = warned_.exchange(false);
        for (const Part& part : parts_) {
            if (part.bytes > 0) std::memcpy(slot.bytes + part.offset, part.halves[half & 1], part.bytes);
        }
        ring_->written();
    }
    busy_.store(false, std::memory_order_release);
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
