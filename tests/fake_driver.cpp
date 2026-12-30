// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "fake_driver.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

#include "core/convert.h"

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
        const std::lock_guard<std::mutex> guard(plan_->lock);
        plan_->position = 0;
        half_ = 0;
        plan_->running = this;
        return ASE_OK;
    }
    ASIOError stop() override {
        plan_->hangIf(Plan::Trouble::StopHangs);
        const std::lock_guard<std::mutex> guard(plan_->lock);
        plan_->running = nullptr;
        return ASE_OK;
    }

    ASIOError getChannels(ASIOInt32* inputs, ASIOInt32* outputs) override {
        const std::lock_guard<std::mutex> guard(plan_->lock);
        *inputs = static_cast<ASIOInt32>(plan_->types.size());
        *outputs = 2;
        return ASE_OK;
    }
    ASIOError getLatencies(ASIOInt32* input, ASIOInt32* output) override {
        const std::lock_guard<std::mutex> guard(plan_->lock);
        *input = plan_->latency;
        *output = plan_->latency;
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
        if (!info->isInput || channel >= plan_->types.size()) return ASE_InvalidParameter;
        info->isActive = ASIOTrue;
        info->channelGroup = 0;
        info->type = plan_->types[channel];
        const std::string name = "Fake " + std::to_string(channel + 1);
        std::memcpy(info->name, name.c_str(), name.size() + 1);
        return ASE_OK;
    }

    ASIOError createBuffers(ASIOBufferInfo* infos, ASIOInt32 count, ASIOInt32 frames,
                            ASIOCallbacks* callbacks) override {
        if (plan_->buffersAnswer != ASE_OK) return plan_->buffersAnswer;
        const std::lock_guard<std::mutex> guard(plan_->lock);
        if (static_cast<size_t>(count) != plan_->types.size() || frames != plan_->frames) return ASE_InvalidMode;
        frames_ = static_cast<size_t>(frames);
        types_ = plan_->types;
        memory_.assign(types_.size() * 2, std::vector<uint8_t>(frames_ * 8));
        for (size_t i = 0; i < types_.size(); ++i) {
            if (!infos[i].isInput) return ASE_InvalidParameter;
            infos[i].buffers[0] = memory_[i * 2].data();
            infos[i].buffers[1] = memory_[i * 2 + 1].data();
        }
        callbacks_ = callbacks;
        timeInfo_ = plan_->timeInfo && callbacks->asioMessage(kAsioSupportsTimeInfo, 0, nullptr, nullptr) == 1;
        return callbacks->asioMessage(kAsioEngineVersion, 0, nullptr, nullptr) >= 2 ? ASE_OK : ASE_InvalidMode;
    }
    ASIOError disposeBuffers() override {
        if (const HWND panel = plan_->panel.exchange(nullptr)) DestroyWindow(panel);
        const std::lock_guard<std::mutex> guard(plan_->lock);
        plan_->running = nullptr;
        callbacks_ = nullptr;
        memory_.clear();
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
    ASIOError outputReady() override { return ASE_NotPresent; }

    // One buffer, on the thread of the test and under the lock of the plan.
    void turn() {
        const uint64_t position = plan_->position;
        for (size_t c = 0; c < types_.size(); ++c) {
            uint8_t* to = memory_[c * 2 + half_].data();
            for (size_t i = 0; i < frames_; ++i) write(types_[c], fakeSample(c, position + i), to, i);
        }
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
        half_ ^= 1;
        plan_->position += frames_;
    }
    ASIOCallbacks* callbacks() const { return callbacks_; }

private:
    ~FakeDriver() { --plan_->alive; }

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
    std::vector<std::vector<uint8_t>> memory_;
};

Plan::Plan() : letGo(CreateEventW(nullptr, TRUE, FALSE, nullptr)) { setInputs(2, ASIOSTFloat32LSB); }

Plan::~Plan() { CloseHandle(letGo); }

void Plan::setInputs(size_t count, ASIOSampleType type) {
    const std::lock_guard<std::mutex> guard(lock);
    types.assign(count, type);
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
