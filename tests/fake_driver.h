// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// Drivers that do what a test wants: any shape, any refusal, any misbehaviour. Nothing
// happens by itself: a buffer comes when the test calls tick(), or when a CardClock does.
//
// Like a real card it plays what stands in its output buffers, whoever wrote it and when.
// Before each call it puts noise into the half that is to be filled, so what the program
// does not write is heard.

#pragma once

#include <windows.h>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/drivers.h"

class FakeDriver;

// How one driver behaves and what has become of it. Shared by the test and the driver.
struct Plan {
    enum class Trouble {
        None,
        CreateHangs,
        InitHangs,
        StartHangs,
        StopHangs,
        OutputsHang,  // starting with outputs
        CreateCrashes,
        InitCrashes,
        StartCrashes,
        PanelStays,  // the settings window is open until letGo
    };

    Plan();
    ~Plan();
    Plan(const Plan&) = delete;
    Plan& operator=(const Plan&) = delete;

    void setInputs(size_t count, ASIOSampleType type);
    void setOutputs(size_t count, ASIOSampleType type);

    // Hands over so many buffers. False when the driver does not run.
    bool tick(int count = 1);
    // The card loses sound: the next buffer begins later.
    void lose(uint64_t frames) { position.fetch_add(frames); }
    // The driver says something to the program, as from its own thread.
    ASIOInt32 say(ASIOInt32 selector, ASIOInt32 value = 0);
    void sayRate(double newRate);

    // Changed by the test only under `lock` once a driver may be there.
    std::mutex lock;
    std::vector<ASIOSampleType> types;
    ASIOInt32 frames = 256;
    double rate = 48000;            // 0: the driver names none
    bool zeroIsAnAnswer = false;    // then it says 0 without calling that an error
    std::vector<double> takes;      // rates the driver lets a program set
    std::vector<double> wasGiven;   // and those that were set
    ASIOInt32 latency = 300;
    std::string words = "The card does not feel like it.";
    bool timeInfo = true;
    bool positions = true;
    bool refuseInit = false;
    ASIOError buffersAnswer = ASE_OK;
    ASIOError startAnswer = ASE_OK;
    ASIOError panelAnswer = ASE_OK;
    std::vector<ASIOSampleType> outTypes;       // of the outputs
    ASIOError buffersWithOutputsAnswer = ASE_OK;
    ASIOError startWithOutputsAnswer = ASE_OK;
    bool brokenByOutputs = false;               // once they failed it does not even start as before
    ASIOInt32 outLatency = 512;
    bool wantsReady = false;                    // supports outputReady()
    bool panelWindow = false;  // the settings are a real window, open until the driver is closed

    std::atomic<Trouble> trouble{Trouble::None};
    HANDLE letGo = nullptr;  // ends what hangs

    std::atomic<int> created{0};  // so many times loaded
    std::atomic<int> alive{0};    // and not yet let go
    std::atomic<int> panels{0};
    std::atomic<HWND> panel{nullptr};
    std::atomic<uint64_t> position{0};

    std::atomic<int> starts{0};             // so many times started
    std::atomic<int> triesWithOutputs{0};   // and so many times asked for buffers with outputs
    std::atomic<bool> outputsOpen{false};
    std::atomic<uint64_t> noise{0};         // output buffers not silent when it started or stopped
    std::atomic<uint64_t> overrun{0};       // and those that were written beyond their end
    std::atomic<uint64_t> readies{0};
    std::atomic<int64_t> longest{0};        // the program's longest answer to a call, in 100 ns
    std::atomic<int64_t> all{0};            // and all of them together

    // What the card played, one entry for each buffer, while `records` is set. Under `lock`.
    struct Heard {
        int start = 0;       // the number of the start it belongs to
        uint64_t first = 0;
        std::vector<std::vector<uint8_t>> bytes;  // channel by channel
    };
    std::atomic<bool> records{false};
    std::vector<Heard> heard;
    // Gets each buffer instead, for a test that takes long. Set before the driver starts.
    std::function<void(const Heard&)> ear;
    // All of one channel since `start`, buffer after buffer.
    std::vector<float> heardFrom(size_t channel, int start = 1);
    // The sample with this number. What was not played is no number.
    float heardAt(size_t channel, uint64_t number, int start = 1);

    // Of the driver.
    void hangIf(Trouble which) const;
    void crashIf(Trouble which) const;
    FakeDriver* running = nullptr;
};

// A thread that calls like the one of a real driver: on time, with the priority that a driver
// gives itself. `speed` is that of the card's own clock.
class CardClock {
public:
    explicit CardClock(std::shared_ptr<Plan> plan, double speed = 1.0);
    ~CardClock() { stop(); }
    CardClock(const CardClock&) = delete;
    CardClock& operator=(const CardClock&) = delete;
    void stop();

    std::atomic<uint64_t> calls{0};
    std::atomic<int64_t> latest{0};  // how late it was itself at most, in 100 ns

private:
    std::atomic<bool> end_{false};
    std::thread thread_;
};

class FakeDrivers final : public core::DriverSource {
public:
    std::map<std::string, std::shared_ptr<Plan>> plans;
    std::atomic<int> listed{0};

    std::shared_ptr<Plan> add(const std::string& name);

    core::DriverList list() override;
    HRESULT create(const std::string& name, IASIO** driver) override;
};

// The sound of a fake card: every sample tells its channel and its number, exact in 24 bit.
float fakeSample(size_t channel, uint64_t number);
