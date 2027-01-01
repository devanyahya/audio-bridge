// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// The finished program from outside: started as people and as other programs start it.
//
//     program_tests path\to\the.exe [path\to\example_player.exe]
//
// It uses the real name of the pipe. When the program runs already, each test waits until
// the name is free. Not free for ten minutes: passed over, with exit code 77. The tests open
// no real driver. Where the program needs one, a test takes the place of a program that runs
// already, with a fake card.

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "about.h"
#include "bench.h"
#include "check.h"
#include "core/wav.h"
#include "fake_driver.h"
#include "pipe_reader.h"

namespace {

constexpr wchar_t kPipe[] = L"\\\\.\\pipe\\" APP_SHORT_NAME_W L"-1";
std::wstring program;
std::wstring examplePlayer;  // empty: it was not built

class Process {
public:
    // Without a console, without handles, in a folder that has nothing to do with it.
    explicit Process(const std::wstring& words, HANDLE output = nullptr, WORD show = SW_HIDE,
                     const std::wstring& exe = program) {
        std::wstring line = L"\"" + exe + L"\" " + words;
        wchar_t folder[MAX_PATH + 1] = {};
        GetTempPathW(MAX_PATH + 1, folder);
        STARTUPINFOW start{};
        start.cb = sizeof start;
        start.dwFlags = STARTF_USESHOWWINDOW;
        start.wShowWindow = show;
        if (output) {
            start.dwFlags |= STARTF_USESTDHANDLES;
            start.hStdOutput = output;
            start.hStdError = output;
        }
        CHECK(CreateProcessW(nullptr, line.data(), nullptr, nullptr, output != nullptr, DETACHED_PROCESS, nullptr,
                             folder, &start, &info_));
    }
    ~Process() {
        if (!info_.hProcess) return;
        if (WaitForSingleObject(info_.hProcess, 0) != WAIT_OBJECT_0) TerminateProcess(info_.hProcess, 98);
        CloseHandle(info_.hThread);
        CloseHandle(info_.hProcess);
    }
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;

    bool runs() const { return WaitForSingleObject(info_.hProcess, 0) == WAIT_TIMEOUT; }
    DWORD id() const { return info_.dwProcessId; }
    // The exit code, or -1 when it still runs after so long.
    long long ends(DWORD patience) const {
        if (WaitForSingleObject(info_.hProcess, patience) != WAIT_OBJECT_0) return -1;
        DWORD code = 0;
        GetExitCodeProcess(info_.hProcess, &code);
        return code;
    }

private:
    PROCESS_INFORMATION info_{};
};

struct Search {
    DWORD process = 0;
    HWND found = nullptr;
};

// A window of the process that can be seen.
HWND visibleWindow(const Process& process) {
    Search search{process.id(), nullptr};
    EnumWindows(
        [](HWND window, LPARAM data) -> BOOL {
            auto* wanted = reinterpret_cast<Search*>(data);
            DWORD owner = 0;
            GetWindowThreadProcessId(window, &owner);
            if (owner != wanted->process || !IsWindowVisible(window)) return TRUE;
            wanted->found = window;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.found;
}

// Nobody has the pipe. A copy that is just ending has a moment for it.
bool nameIsFree() {
    PipeReader already;
    return !already.connect(kPipe, 0) && already.error() == ERROR_FILE_NOT_FOUND;
}

std::string outputOf(const std::wstring& words, long long& code, const std::wstring& exe = program) {
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    HANDLE from = nullptr;
    HANDLE to = nullptr;
    CreatePipe(&from, &to, &inherit, 0);
    SetHandleInformation(from, HANDLE_FLAG_INHERIT, 0);
    const Process process(words, to, SW_HIDE, exe);
    CloseHandle(to);
    std::string text;
    char part[4096];
    DWORD count = 0;
    while (ReadFile(from, part, sizeof part, &count, nullptr) && count > 0) text.append(part, count);
    CloseHandle(from);
    code = process.ends(5000);
    return text;
}

}  // namespace

TEST(program_command_line) {
    long long code = -1;
    outputOf(L"list", code);
    CHECK(code == 0);
    const std::string help = outputOf(L"help", code);
    CHECK(code == 0 && help.find(APP_NAME " " APP_VERSION " " APP_STAGE) == 0);
    CHECK(help.find("Opens your sound card through its ASIO\xC2\xAE driver.") != std::string::npos);
    CHECK(help.find("ASIO is a registered trademark of Steinberg Media Technologies GmbH.") != std::string::npos);
    for (const wchar_t* words : {L"nonsense", L"serve now", L"list all", L"levels", L"save \"x\"",
                                 L"save x y.wav --channels 0", L"save x y.wav --seconds -1", L"save x y.wav --channels",
                                 L"play", L"play x", L"play x y.wav --channels 1,1", L"play x y.wav --seconds 3"}) {
        outputOf(words, code);
        CHECK(code == 2);
    }
    const std::string nobody = outputOf(L"levels \"No such driver\"", code);
    CHECK(code == 1 && nobody.find("There is no driver \"No such driver\"") != std::string::npos);
    const std::string nothing = outputOf(L"play \"No such driver\" nothing.wav", code);
    CHECK(code == 1 && nothing.find("The file could not be opened.") != std::string::npos);
}

namespace {

// The sample with this number, never 0.
float written(size_t channel, uint64_t number) {
    return static_cast<float>(channel * 4096 + number % 4096 + 1) / 524288.0f;
}

std::wstring makeWav(const TestFolder& folder, uint32_t channels, uint32_t rate, uint64_t frames) {
    static int number = 0;
    const std::wstring path = folder.path + L"\\sound " + std::to_wstring(++number) + L".wav";
    std::vector<float> samples;
    for (uint64_t i = 0; i < frames; ++i) {
        for (size_t c = 0; c < channels; ++c) samples.push_back(written(c, i));
    }
    core::WavFile file;
    CHECK(file.create(path, channels, rate) && file.add(reinterpret_cast<const uint8_t*>(samples.data()), frames));
    return path;
}

// What the card played of the file in `channel`, in its order and without a hole: the number
// of the first frame heard at full level, or -1. Up to the last 2 ms.
long long heardWell(const std::vector<float>& heard, size_t channel, uint64_t frames) {
    size_t begin = 0;
    while (begin < heard.size() && heard[begin] == 0.0f) ++begin;
    if (begin + frames > heard.size()) return -1;
    for (uint64_t i = 200; i + 200 < frames; ++i) {
        if (heard[begin + i] != written(channel, i)) return -1;
    }
    for (size_t i = begin + frames; i < heard.size(); ++i) {
        if (heard[i] != 0.0f) return -1;
    }
    return static_cast<long long>(begin);
}

}  // namespace

TEST(program_plays_a_file) {
    const TestFolder folder;
    Bench bench;
    bench.options.pipe = kPipe;
    bench.options.silenceTime = 2000;
    const auto plan = bench.drivers->add("A");
    plan->setOutputs(4, ASIOSTInt32LSB);
    plan->records = true;
    REQUIRE(bench.start());
    PipeReader witness;  // keeps the card open, so that there is one start only
    REQUIRE(witness.connect(kPipe) && witness.hears("hello"));
    REQUIRE(witness.asks(R"({"do":"open","driver":"A","outputs":true})", "opened"));
    CardClock clock(plan);

    const std::wstring two = makeWav(folder, 2, 48000, 48'000);
    long long code = -1;
    std::string said = outputOf(L"play A \"" + two + L"\" --channels 4,2", code);
    std::printf("%s", said.c_str());
    CHECK(code == 0 && said.find("\"A\": 48000 Hz, buffer 256, latency 512, 4 outputs") != std::string::npos);
    CHECK(said.find("1.0 seconds played.") != std::string::npos && said.find("interrupted") == std::string::npos);
    {
        const long long begin = heardWell(plan->heardFrom(3), 0, 48'000);
        CHECK(begin > 0 && begin == heardWell(plan->heardFrom(1), 1, 48'000));
        for (const size_t other : {size_t{0}, size_t{2}}) {
            for (const float sample : plan->heardFrom(other)) {
                if (sample != 0.0f) {
                    CHECK(!"silence");
                    break;
                }
            }
        }
    }

    // Without --channels on the first ones, and one channel on several.
    const auto forget = [&] {
        const std::lock_guard<std::mutex> guard(plan->lock);
        plan->heard.clear();
    };
    forget();
    outputOf(L"play A \"" + two + L"\"", code);
    CHECK(code == 0 && heardWell(plan->heardFrom(0), 0, 48'000) > 0 && heardWell(plan->heardFrom(1), 1, 48'000) > 0);
    forget();
    const std::wstring one = makeWav(folder, 1, 48000, 10'000);
    outputOf(L"play A \"" + one + L"\" --channels 3,1,2", code);
    CHECK(code == 0);
    for (size_t c = 0; c < 3; ++c) CHECK(heardWell(plan->heardFrom(c), 0, 10'000) > 0);

    // What does not fit is said, and nothing is heard.
    forget();
    const std::wstring wide = makeWav(folder, 6, 48000, 1000);
    const std::wstring other = makeWav(folder, 2, 44100, 1000);
    struct Case {
        std::wstring words;
        const char* answer;
    };
    for (const Case& refused :
         {Case{L"play A \"" + other + L"\"", "The file has 44100 Hz, and the card runs at 48000 Hz."},
          Case{L"play A \"" + wide + L"\"", "The card has only 4 outputs."},
          Case{L"play A \"" + wide + L"\" --channels 1,2", "The file has 6 channels, and --channels names 2."},
          Case{L"play A \"" + two + L"\" --channels 1,5", "The card has only 4 outputs."},
          Case{L"play B \"" + two + L"\"", "There is no driver \"B\"."}}) {
        said = outputOf(refused.words, code);
        CHECK(code == 1 && said.find(refused.answer) != std::string::npos);
    }
    for (size_t c = 0; c < 4; ++c) {
        for (const float sample : plan->heardFrom(c)) {
            if (sample != 0.0f) {
                CHECK(!"silence");
                break;
            }
        }
    }

    // The driver is opened again in the middle: the file goes on.
    forget();
    const std::wstring longer = makeWav(folder, 2, 48000, 96'000);
    std::thread again([&] {
        soon([&] { return bench.status().playing == 1; });
        Sleep(700);
        plan->say(kAsioResetRequest);
    });
    said = outputOf(L"play A \"" + longer + L"\"", code);
    again.join();
    CHECK(code == 0 && said.find("The driver stopped (reset).") != std::string::npos);
    CHECK(said.find("2.0 seconds played.") != std::string::npos);
    std::vector<float> rest = plan->heardFrom(0, plan->starts);
    while (!rest.empty() && rest.back() == 0.0f) rest.pop_back();
    REQUIRE(rest.size() > 1000);
    CHECK(rest[rest.size() - 500] == written(0, 96'000 - 500));  // its end was heard at its place
    clock.stop();

    plan->buffersWithOutputsAnswer = ASE_InvalidMode;
    REQUIRE(witness.asks(R"({"do":"reopen"})", "closed"));
    said = outputOf(L"play A \"" + two + L"\"", code);
    CHECK(code == 1 && said.find("The card does not start with its outputs.") != std::string::npos);
}

TEST(program_example_of_a_player) {
    if (examplePlayer.empty()) {
        std::puts("    there is none: not tried");
        return;
    }
    Bench bench;
    bench.options.pipe = kPipe;
    bench.options.silenceTime = 2000;
    const auto plan = bench.drivers->add("A \"1\"");
    plan->rate = 44100;
    plan->records = true;
    REQUIRE(bench.start());
    CardClock clock(plan);
    long long code = -1;
    const std::string said = outputOf(APP_SHORT_NAME_W L" \"A \\\"1\\\"\"", code, examplePlayer);
    CHECK(code == 0 && said.find("too late") == std::string::npos);
    const std::vector<float> heard = plan->heardFrom(1);
    size_t begin = 0;
    while (begin < heard.size() && heard[begin] == 0.0f) ++begin;
    REQUIRE(heard.size() > begin + 44100 * 4);
    bool same = true;
    for (size_t i = begin + 100; i < begin + 44100 * 4; ++i) {
        same = same && std::fabs(heard[i] - 0.1 * std::sin(6.283185307179586 * 440 * static_cast<double>(i) / 44100)) < 1e-6;
    }
    CHECK(same);
}

TEST(program_serve_ends_when_nobody_reads) {
    const ULONGLONG start = GetTickCount64();
    const Process first(L"serve");
    PipeReader reader;
    REQUIRE(reader.connect(kPipe));
    REQUIRE(reader.hears("hello"));
    CHECK(reader.field("program") == APP_NAME && reader.field("version") == APP_VERSION);
    CHECK(!visibleWindow(first));

    // A second one of the same kind is not needed.
    CHECK(Process(L"serve").ends(3000) == 0);
    CHECK(first.runs());

    // A reader keeps it, also when it asks for nothing.
    while (GetTickCount64() - start < 36'000) Sleep(200);
    CHECK(first.runs());
    REQUIRE(reader.asks(R"({"do":"status"})", "closed"));
    reader.leave();
    const ULONGLONG left = GetTickCount64();
    CHECK(first.ends(40'000) == 0);
    const ULONGLONG passed = GetTickCount64() - left;
    std::printf("    ended after %.1f seconds\n", static_cast<double>(passed) / 1000);
    CHECK(passed >= 29'000 && passed <= 34'000);
}

TEST(program_serve_shows_its_window_when_asked) {
    const Process first(L"serve");
    PipeReader reader;
    REQUIRE(reader.connect(kPipe) && reader.hears("hello"));
    CHECK(!visibleWindow(first));

    const Process byHand(L"", nullptr, SW_SHOWNORMAL);
    CHECK(byHand.ends(8000) == 0);
    REQUIRE(soon([&] { return visibleWindow(first) != nullptr; }, 3000));
    reader.leave();
    // While the window is there it does not end by itself.
    Sleep(33'000);
    CHECK(first.runs());
    PostMessageW(visibleWindow(first), WM_CLOSE, 0, 0);
    CHECK(first.ends(5000) == 0);  // nobody has read for long enough already
}

TEST(program_by_hand_ends_with_its_window) {
    const Process first(L"", nullptr, SW_SHOWNORMAL);
    REQUIRE(soon([&] { return visibleWindow(first) != nullptr; }, 8000));
    CHECK(Process(L"serve").ends(3000) == 0);
    {
        PipeReader reader;
        REQUIRE(reader.connect(kPipe) && reader.hears("hello"));
        PostMessageW(visibleWindow(first), WM_CLOSE, 0, 0);
        CHECK(soon([&] { return visibleWindow(first) == nullptr; }, 3000));
        CHECK(reader.asks(R"({"do":"status"})", "closed"));  // it stays for its reader
        CHECK(Process(L"").ends(8000) == 0);
        CHECK(soon([&] { return visibleWindow(first) != nullptr; }, 3000));
    }
    Sleep(300);
    PostMessageW(visibleWindow(first), WM_CLOSE, 0, 0);
    CHECK(first.ends(5000) == 0);
}

int main() {
    int count = 0;
    wchar_t** words = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!words || count < 2) return 2;
    program = words[1];
    if (count > 2) examplePlayer = words[2];
    for (std::wstring* path : {&program, &examplePlayer}) std::replace(path->begin(), path->end(), L'/', L'\\');
    int bad = 0;
    for (const check::Test& test : check::tests()) {
        std::printf("%s\n", test.name);
        std::fflush(stdout);
        if (!nameIsFree()) {
            std::puts("    the program runs already, waiting for its end");
            std::fflush(stdout);
            // Asked rarely: asking is a visit of a reader, which keeps the other one alive.
            if (!soon([] { Sleep(40'000); return nameIsFree(); }, 600'000)) {
                std::puts("    passed over");
                return bad > 0 ? 1 : 77;
            }
        }
        const int before = check::failures();
        try {
            test.run();
        } catch (const check::Stop&) {
        }
        if (check::failures() > before) ++bad;
    }
    std::printf("\n%d tests, %d of them not good\n", static_cast<int>(check::tests().size()), bad);
    return bad > 0 ? 1 : 0;
}
