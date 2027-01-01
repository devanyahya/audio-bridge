// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "fake_driver.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

#include "core/clock.h"
#include "core/convert.h"
#include "core/priority.h"

namespace {
constexpr uint8_t kNoise = 0x5A;
constexpr size_t kGuard = 32;  // bytes behind each output buffer that nobody may touch
}  // namespace

float fakeSample(size_t channel, uint64_t number) {
    // Up to 63 channels stay below full scale.
    return static_cast<float>(channel * 4096 + number % 4096) / 262144.0f;
}

class FakeDriver final : public IASIO {
public:
    explicit FakeDriver(std::shared_ptr<Plan> plan) : plan_(std::move(plan)) {
        ++plan_->created;
        ++plan_->alive;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** result) override {
        AddRef();
        *result = this;
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --references_;
        if (left == 0) delete this;
        return left;
    }

    ASIOBool init(void* window) override {
        plan_->hangIf(Plan::Trouble::InitHangs);
        plan_->crashIf(Plan::Trouble::InitCrashes);
        window_ = static_cast<HWND>(window);
        return window && !plan_->refuseInit ? ASIOTrue : ASIOFalse;
    }
    void getDriverName(char* name) override { std::strcpy(name, "Fake"); }
    ASIOInt32 getDriverVersion() override { return 1; }
    void getErrorMessage(char* text) override {
        const size_t length = std::min<size_t>(plan_->words.size(), kASIOErrorMessageLength - 1);
        std::memcpy(text, plan_->words.data(), length);
        text[length] = '\0';
    }

    ASIOError start() override {
        plan_->hangIf(Plan::Trouble::StartHangs);
        plan_->crashIf(Plan::Trouble::StartCrashes);
        if (plan_->startAnswer != ASE_OK) return plan_->startAnswer;
        if (!outTypes_.empty()) {
            plan_->hangIf(Plan::Trouble::OutputsHang);
            if (plan_->startWithOutputsAnswer != ASE_OK) {
                failedWithOutputs_ = true;
                return plan_->startWithOutputsAnswer;
            }
        }
        if (plan_->brokenByOutputs && failedWithOutputs_) return ASE_HWMalfunction;
        const std::lock_guard<std::mutex> guard(plan_->lock);
        plan_->position = 0;
        half_ = 0;
        lookForNoise();  // the second half sounds first, before anybody is called
        ++plan_->starts;
        plan_->outputsOpen = !outTypes_.empty();
        plan_->running = this;
        return ASE_OK;
    }
    ASIOError stop() override {
        {
            // A card that is not stopped well would go on with these.
            const std::lock_guard<std::mutex> guard(plan_->lock);
            lookForNoise();
        }
        plan_->hangIf(Plan::Trouble::StopHangs);
        const std::lock_guard<std::mutex> guard(plan_->lock);
        plan_->running = nullptr;
        return ASE_OK;
    }

    ASIOError getChannels(ASIOInt32* inputs, ASIOInt32* outputs) override {
        const std::lock_guard<std::mutex> guard(plan_->lock);
        *inputs = static_cast<ASIOInt32>(plan_->types.size());
        *outputs = static_cast<ASIOInt32>(plan_->outTypes.size());
        return ASE_OK;
    }
    ASIOError getLatencies(ASIOInt32* input, ASIOInt32* output) override {
        const std::lock_guard<std::mutex> guard(plan_->lock);
        *input = plan_->latency;
        *output = plan_->outLatency;
        return ASE_OK;
    }
    ASIOError getBufferSize(ASIOInt32* least, ASIOInt32* most, ASIOInt32* preferred, ASIOInt32* steps) override {
        const std::lock_guard<std::mutex> guard(plan_->lock);
        *least = *most = *preferred = plan_->frames;
        *steps = 0;
        return ASE_OK;
    }
    ASIOError canSampleRate(ASIOSampleRate rate) override {
        const std::lock_guard<std::mutex> guard(plan_->lock);
        const auto& takes = plan_->takes;
        return std::find(takes.begin(), takes.end(), rate) != takes.end() ? ASE_OK : ASE_NoClock;
    }
    ASIOError getSampleRate(ASIOSampleRate* rate) override {
        const std::lock_guard<std::mutex> guard(plan_->lock);
        *rate = plan_->rate;
        return plan_->rate > 0 || plan_->zeroIsAnAnswer ? ASE_OK : ASE_NoClock;
    }
    ASIOError setSampleRate(ASIOSampleRate rate) override {
        if (canSampleRate(rate) != ASE_OK) return ASE_InvalidMode;
        const std::lock_guard<std::mutex> guard(plan_->lock);
        plan_->wasGiven.push_back(rate);
        plan_->rate = rate;
        return ASE_OK;
    }
    ASIOError getClockSources(ASIOClockSource*, ASIOInt32* count) override {
        *count = 0;
        return ASE_OK;
    }
    ASIOError setClockSource(ASIOInt32) override { return ASE_NotPresent; }
    ASIOError getSamplePosition(ASIOSamples* samples, ASIOTimeStamp* stamp) override {
        if (!plan_->positions) return ASE_SPNotAdvancing;
        const uint64_t position = plan_->position;
        samples->hi = static_cast<ASIOUInt32>(position >> 32);
        samples->lo = static_cast<ASIOUInt32>(position);
        stamp->hi = stamp->lo = 0;
        return ASE_OK;
    }
    ASIOError getChannelInfo(ASIOChannelInfo* info) override {
        const std::lock_guard<std::mutex> guard(plan_->lock);
        const auto channel = static_cast<size_t>(info->channel);
        const std::vector<ASIOSampleType>& types = info->isInput ? plan_->types : plan_->outTypes;
        if (channel >= types.size()) return ASE_InvalidParameter;
        info->isActive = ASIOTrue;
        info->channelGroup = 0;
        info->type = types[channel];
        const std::string name = (info->isInput ? "Fake " : "Fake out ") + std::to_string(channel + 1);
        std::memcpy(info->name, name.c_str(), name.size() + 1);
        return ASE_OK;
    }

    ASIOError createBuffers(ASIOBufferInfo* infos, ASIOInt32 count, ASIOInt32 frames,
                            ASIOCallbacks* callbacks) override {
        if (plan_->buffersAnswer != ASE_OK) return plan_->buffersAnswer;
        const std::lock_guard<std::mutex> guard(plan_->lock);
        const size_t inputs = plan_->types.size();
        const auto all = static_cast<size_t>(count);
        // All inputs, and all outputs or none. Nothing at all is no order.
        if (!memory_.empty() || !outMemory_.empty() || all == 0 || frames != plan_->frames) return ASE_InvalidMode;
        if (all != inputs && all != inputs + plan_->outTypes.size()) return ASE_InvalidMode;
        if (all > inputs) {
            ++plan_->triesWithOutputs;
            if (plan_->buffersWithOutputsAnswer != ASE_OK) {
                failedWithOutputs_ = true;
                return plan_->buffersWithOutputsAnswer;
            }
        } else if (plan_->brokenByOutputs && failedWithOutputs_) {
            return ASE_HWMalfunction;
        }
        frames_ = static_cast<size_t>(frames);
        types_ = plan_->types;
        outTypes_ = all > inputs ? plan_->outTypes : std::vector<ASIOSampleType>();
        memory_.assign(types_.size() * 2, std::vector<uint8_t>(frames_ * 8));
        outMemory_.assign(outTypes_.size() * 2, std::vector<uint8_t>(frames_ * 8 + kGuard, kNoise));
        for (size_t i = 0; i < all; ++i) {
            const bool input = i < inputs;
            const size_t number = input ? i : i - inputs;
            if ((infos[i].isInput != ASIOFalse) != input || infos[i].channelNum != static_cast<ASIOInt32>(number)) {
                return ASE_InvalidParameter;
            }
            std::vector<std::vector<uint8_t>>& memory = input ? memory_ : outMemory_;
            infos[i].buffers[0] = memory[number * 2].data();
            infos[i].buffers[1] = memory[number * 2 + 1].data();
        }
        callbacks_ = callbacks;
        timeInfo_ = plan_->timeInfo && callbacks->asioMessage(kAsioSupportsTimeInfo, 0, nullptr, nullptr) == 1;
        return callbacks->asioMessage(kAsioEngineVersion, 0, nullptr, nullptr) >= 2 ? ASE_OK : ASE_InvalidMode;
    }
    ASIOError disposeBuffers() override {
        if (const HWND panel = plan_->panel.exchange(nullptr)) DestroyWindow(panel);
        const std::lock_guard<std::mutex> guard(plan_->lock);
        plan_->running = nullptr;
        plan_->outputsOpen = false;
        callbacks_ = nullptr;
        memory_.clear();
        outMemory_.clear();
        outTypes_.clear();
        return ASE_OK;
    }

    ASIOError controlPanel() override {
        ++plan_->panels;
        if (plan_->panelWindow) {
            // As a driver does it: owned by the window it was given, and simply shown.
            plan_->panel = CreateWindowExW(0, L"STATIC", L"Settings of a fake driver", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                           200, 200, 300, 120, window_, nullptr, nullptr, nullptr);
        }
        plan_->hangIf(Plan::Trouble::PanelStays);
        return plan_->panelAnswer;
    }
    ASIOError future(ASIOInt32, void*) override { return ASE_NotPresent; }
    ASIOError outputReady() override {
        if (!plan_->wantsReady) return ASE_NotPresent;
        ++plan_->readies;
        // It takes the half at once. What is written after this is not heard.
        if (inCall_ && !taken_) take();
        return ASE_OK;
    }

    // One buffer, on the thread of the test and under the lock of the plan.
    void turn() {
        const uint64_t position = plan_->position;
        for (size_t c = 0; c < types_.size(); ++c) {
            uint8_t* to = memory_[c * 2 + half_].data();
            for (size_t i = 0; i < frames_; ++i) write(types_[c], fakeSample(c, position + i), to, i);
        }
        for (size_t c = 0; c < outTypes_.size(); ++c) {
            std::fill(outMemory_[c * 2 + half_].begin(), outMemory_[c * 2 + half_].end(), kNoise);
        }
        inCall_ = true;
        taken_ = false;
        const int64_t before = core::now();
        if (timeInfo_) {
            ASIOTime time{};
            time.timeInfo.speed = 1;
            time.timeInfo.sampleRate = plan_->rate;
            time.timeInfo.flags = kSystemTimeValid | kSampleRateValid;
            if (plan_->positions) {
                time.timeInfo.flags |= kSamplePositionValid;
                time.timeInfo.samplePosition.hi = static_cast<ASIOUInt32>(position >> 32);
                time.timeInfo.samplePosition.lo = static_cast<ASIOUInt32>(position);
            }
            callbacks_->bufferSwitchTimeInfo(&time, static_cast<ASIOInt32>(half_), ASIOFalse);
        } else {
            callbacks_->bufferSwitch(static_cast<ASIOInt32>(half_), ASIOFalse);
        }
        const int64_t passed = core::now() - before;
        plan_->longest = std::max<int64_t>(plan_->longest, passed);
        plan_->all += passed;
        if (!taken_) take();
        inCall_ = false;
        half_ ^= 1;
        plan_->position += frames_;
    }
    // The card takes the half that was filled.
    void take() {
        taken_ = true;
        if (outTypes_.empty()) return;
        Plan::Heard heard;
        heard.start = plan_->starts;
        heard.first = plan_->position;
        for (size_t c = 0; c < outTypes_.size(); ++c) {
            const std::vector<uint8_t>& memory = outMemory_[c * 2 + half_];
            const auto end = memory.begin() + static_cast<std::ptrdiff_t>(core::sampleBytes(outTypes_[c]) * frames_);
            if (std::any_of(end, memory.end(), [](uint8_t b) { return b != kNoise; })) ++plan_->overrun;
            if (plan_->records || plan_->ear) heard.bytes.emplace_back(memory.begin(), end);
        }
        if (plan_->ear) plan_->ear(heard);
        if (plan_->records) plan_->heard.push_back(std::move(heard));
    }
    ASIOCallbacks* callbacks() const { return callbacks_; }

private:
    ~FakeDriver() { --plan_->alive; }

    void lookForNoise() {
        for (size_t i = 0; i < outMemory_.size(); ++i) {
            const size_t bytes = core::sampleBytes(outTypes_[i / 2]) * frames_;
            if (std::any_of(outMemory_[i].begin(), outMemory_[i].begin() + static_cast<std::ptrdiff_t>(bytes),
                            [](uint8_t b) { return b != 0; })) {
                ++plan_->noise;
            }
        }
    }

    static void write(ASIOSampleType type, float sample, uint8_t* to, size_t index) {
        const size_t bytes = core::sampleBytes(type);
        if (type == ASIOSTFloat32LSB) {
            std::memcpy(to + index * 4, &sample, 4);
        } else if (type == ASIOSTInt24LSB || type == ASIOSTInt32LSB) {
            const auto whole = static_cast<int32_t>(std::lround(static_cast<double>(sample) * 2147483648.0));
            uint8_t all[4] = {};
            std::memcpy(all, &whole, 4);
            std::memcpy(to + index * bytes, all + 4 - bytes, bytes);
        } else {
            to[index] = 0x69;  // the silence of DSD, which is not zero
        }
    }

    const std::shared_ptr<Plan> plan_;
    std::atomic<ULONG> references_{1};
    HWND window_ = nullptr;
    ASIOCallbacks* callbacks_ = nullptr;
    bool timeInfo_ = false;
    size_t frames_ = 0;
    size_t half_ = 0;
    std::vector<ASIOSampleType> types_;
    std::vector<ASIOSampleType> outTypes_;
    std::vector<std::vector<uint8_t>> memory_;
    std::vector<std::vector<uint8_t>> outMemory_;
    bool failedWithOutputs_ = false;
    bool inCall_ = false;
    bool taken_ = false;
};

Plan::Plan() : letGo(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
    setInputs(2, ASIOSTFloat32LSB);
    setOutputs(2, ASIOSTFloat32LSB);
}

Plan::~Plan() { CloseHandle(letGo); }

void Plan::setInputs(size_t count, ASIOSampleType type) {
    const std::lock_guard<std::mutex> guard(lock);
    types.assign(count, type);
}

void Plan::setOutputs(size_t count, ASIOSampleType type) {
    const std::lock_guard<std::mutex> guard(lock);
    outTypes.assign(count, type);
}

std::vector<float> Plan::heardFrom(size_t channel, int start) {
    const std::lock_guard<std::mutex> guard(lock);
    std::vector<float> all;
    for (const Heard& one : heard) {
        if (one.start != start || channel >= one.bytes.size()) continue;
        const size_t count = one.bytes[channel].size() / core::sampleBytes(outTypes[channel]);
        all.resize(all.size() + count);
        core::toFloat(outTypes[channel], one.bytes[channel].data(), all.data() + all.size() - count, count);
    }
    return all;
}

float Plan::heardAt(size_t channel, uint64_t number, int start) {
    const std::lock_guard<std::mutex> guard(lock);
    for (const Heard& one : heard) {
        if (one.start != start || channel >= one.bytes.size() || number < one.first) continue;
        const size_t bytes = core::sampleBytes(outTypes[channel]);
        const uint64_t at = number - one.first;
        if (at >= one.bytes[channel].size() / bytes) continue;
        float value = 0;
        core::toFloat(outTypes[channel], one.bytes[channel].data() + at * bytes, &value, 1);
        return value;
    }
    return std::numeric_limits<float>::quiet_NaN();
}

CardClock::CardClock(std::shared_ptr<Plan> plan, double speed) {
    thread_ = std::thread([this, plan, speed] {
        const core::SoundPriority priority;
        const HANDLE timer =
            CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        const double each = plan->frames / (plan->rate * speed) * core::kSecond;
        const int64_t start = core::now();
        uint64_t due = 0;
        while (!end_) {
            const int64_t left = start + static_cast<int64_t>(static_cast<double>(due + 1) * each) - core::now();
            if (left > 0) {
                LARGE_INTEGER time;
                time.QuadPart = -left;
                SetWaitableTimer(timer, &time, 0, nullptr, nullptr, FALSE);
                WaitForSingleObject(timer, 100);
                continue;
            }
            latest = std::max<int64_t>(latest, -left);
            if (plan->tick()) ++calls;
            ++due;
        }
        CloseHandle(timer);
    });
}

void CardClock::stop() {
    end_ = true;
    if (thread_.joinable()) thread_.join();
}

bool Plan::tick(int count) {
    for (int i = 0; i < count; ++i) {
        const std::lock_guard<std::mutex> guard(lock);
        if (!running) return false;
        running->turn();
    }
    return true;
}

ASIOInt32 Plan::say(ASIOInt32 selector, ASIOInt32 value) {
    const std::lock_guard<std::mutex> guard(lock);
    return running ? running->callbacks()->asioMessage(selector, value, nullptr, nullptr) : -1;
}

void Plan::sayRate(double newRate) {
    const std::lock_guard<std::mutex> guard(lock);
    rate = newRate;
    if (running) running->callbacks()->sampleRateDidChange(newRate);
}

void Plan::hangIf(Trouble which) const {
    if (trouble == which) WaitForSingleObject(letGo, INFINITE);
}

void Plan::crashIf(Trouble which) const {
    if (trouble != which) return;
    int* volatile nowhere = nullptr;
    *nowhere = 1;
}

std::shared_ptr<Plan> FakeDrivers::add(const std::string& name) {
    auto plan = std::make_shared<Plan>();
    plans[name] = plan;
    return plan;
}

core::DriverList FakeDrivers::list() {
    ++listed;
    core::DriverList result;
    for (const auto& [name, plan] : plans) result.names.push_back(name);
    return result;
}

HRESULT FakeDrivers::create(const std::string& name, IASIO** driver) {
    *driver = nullptr;
    const auto found = plans.find(name);
    if (found == plans.end()) return REGDB_E_CLASSNOTREG;
    const std::shared_ptr<Plan> plan = found->second;
    plan->hangIf(Plan::Trouble::CreateHangs);
    plan->crashIf(Plan::Trouble::CreateCrashes);
    *driver = new FakeDriver(plan);
    return S_OK;
}
