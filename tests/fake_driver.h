// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// Drivers that do what a test wants: any shape, any refusal, any misbehaviour. Nothing
// happens by itself: a buffer comes when the test calls tick().

#pragma once

#include <windows.h>

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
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
    bool panelWindow = false;  // the settings are a real window, open until the driver is closed

    std::atomic<Trouble> trouble{Trouble::None};
    HANDLE letGo = nullptr;  // ends what hangs

    std::atomic<int> created{0};  // so many times loaded
    std::atomic<int> alive{0};    // and not yet let go
    std::atomic<int> panels{0};
    std::atomic<HWND> panel{nullptr};
    std::atomic<uint64_t> position{0};

    // Of the driver.
    void hangIf(Trouble which) const;
    void crashIf(Trouble which) const;
    FakeDriver* running = nullptr;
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
