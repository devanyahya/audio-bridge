// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "app/command_line.h"

#include <windows.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <system_error>

#include "about.h"
#include "app/client.h"
#include "app/console.h"
#include "core/crash.h"
#include "core/server.h"
#include "core/text.h"
#include "core/wav.h"

namespace app {

namespace {

// Ctrl+C, or the console is closed.
Client* interrupted = nullptr;

BOOL WINAPI onInterrupt(DWORD) {
    if (interrupted) interrupted->interrupt();
    return TRUE;
}

std::string usage() {
    const std::string name = APP_SHORT_NAME;
    return std::string(APP_NAME) + " " + APP_VERSION + " " + APP_STAGE + "\n" + core::narrow(APP_PURPOSE_W) +
           "\n\n"
           "  " + name + "                         the window\n"
           "  " + name + " list                    the drivers installed\n"
           "  " + name + " levels \"driver\"         the level of every input, until Ctrl+C\n"
           "  " + name + " save \"driver\" sound.wav [--channels 1,2] [--seconds 10]\n"
           "                                      the inputs into a file; without --channels\n"
           "                                      all of them, without --seconds until Ctrl+C\n"
           "  " + name + " play \"driver\" sound.wav [--channels 1,2]\n"
           "                                      a file on the outputs, once; without --channels\n"
           "                                      on the first ones. It must have the card's rate\n"
           "  " + name + " serve                   no window, for programs that start it themselves\n"
           "\n" + core::narrow(APP_TRADEMARK_W) + "\n";
}

struct Task {
    std::string driver;
    bool play = false;
    std::wstring file;                // empty: levels
    std::vector<uint32_t> channels;   // counted from 0; empty: all
    double seconds = 0;               // 0: until Ctrl+C
};

template <typename T>
bool readNumber(std::string_view text, T& value) {
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc() && end == text.data() + text.size();
}

// "1,2" as people count, from 1.
bool readChannels(std::string_view text, std::vector<uint32_t>& channels) {
    while (true) {
        const size_t comma = text.find(',');
        uint32_t number = 0;
        if (!readNumber(text.substr(0, comma), number) || number < 1 || number > core::kMostInputs) return false;
        if (std::find(channels.begin(), channels.end(), number - 1) != channels.end()) return false;
        channels.push_back(number - 1);
        if (comma == std::string_view::npos) return true;
        text.remove_prefix(comma + 1);
    }
}

bool readTask(const std::vector<std::wstring>& words, Task& task) {
    const bool save = words[0] == L"save";
    task.play = words[0] == L"play";
    const bool file = save || task.play;
    const size_t fixed = file ? 3 : 2;
    if (words.size() < fixed) return false;
    task.driver = core::narrow(words[1]);
    if (file) task.file = words[2];
    if (!file && words.size() > fixed) return false;
    for (size_t i = fixed; i < words.size(); i += 2) {
        if (i + 1 >= words.size()) return false;
        const std::string value = core::narrow(words[i + 1]);
        if (words[i] == L"--channels") {
            task.channels.clear();
            if (!readChannels(value, task.channels)) return false;
        } else if (save && words[i] == L"--seconds") {
            if (!readNumber(value, task.seconds) || !(task.seconds > 0) || !std::isfinite(task.seconds)) return false;
        } else {
            return false;
        }
    }
    return !task.driver.empty() && (!file || !task.file.empty());
}

// Why a driver could not be opened, for people.
std::string whyNot(const Client& client, const std::string& driver) {
    const std::string code = client.field("code");
    const std::string words = client.field("text");
    if (code == "unknown-driver") {
        return "There is no driver \"" + driver + "\". \"" APP_SHORT_NAME " list\" shows them all.";
    }
    if (code == "other-driver") {
        return "\"" + client.field("driver") +
               "\" is open for other programs, and only one driver can be open at a time.";
    }
    if (code == "in-use") return "The driver does not start. Mostly another program has the card.\n" + words;
    return "The driver could not be opened.\n" + words;
}

constexpr char kConnectionEnded[] = "The connection to the driver ended. Mostly the program that kept it has ended.";

std::string decibels(float peak) {
    if (!(peak > 0)) return "  -inf";
    char text[32] = {};
    std::snprintf(text, sizeof text, "%6.1f", 20.0 * std::log10(static_cast<double>(peak)));
    return text;
}

std::vector<std::string> channelNames(const Client& client) {
    std::vector<std::string> names;
    if (const core::json::Value* channels = client.text().find("channels")) {
        for (const core::json::Value& channel : channels->items) {
            const core::json::Value* name = channel.find("name");
            names.push_back(name ? name->string : std::string());
        }
    }
    return names;
}

// Both levels and save: opens the driver and works until it is done or interrupted.
class Worker {
public:
    Worker(Console& console, Client& client, const Task& task) : console_(console), client_(client), task_(task) {}

    int run() {
        if (client_.next() != Client::Got::Text || !client_.textIs("hello")) return lostConnection();
        const std::string open = core::json::Writer().text("do", "open").text("driver", task_.driver).done();
        if (!client_.send(open)) return lostConnection();
        for (;;) {
            const Client::Got got = client_.next();
            if (got == Client::Got::Ended) return client_.interrupted() ? end() : lostConnection();
            if (got == Client::Got::Sound) {
                if (!sound()) return end();
            } else if (!text()) {
                return end();
            }
        }
    }

private:
    bool saving() const { return !task_.file.empty(); }

    int lostConnection() {
        fail(kConnectionEnded);
        return end();
    }

    int end() {
        if (!saving() || !file_.finish()) {
            if (saving()) {
                console_.error("The file could not be finished. " + core::windowsError(GetLastError()) + "\n");
                failed_ = true;
            }
        } else if (file_.frames() > 0) {
            char line[200] = {};
            std::snprintf(line, sizeof line, "%.1f seconds saved.\n", static_cast<double>(file_.frames()) / rate_);
            console_.print(line);
            if (missing_ > 0) {
                console_.print(std::to_string(missing_) + " frames were missing. The file is silent there.\n");
            }
        }
        return failed_ ? core::kFailed : core::kEndedWell;
    }

    bool fail(const std::string& words) {
        console_.error(words + "\n");
        failed_ = true;
        return false;
    }

    // A message. False: the work is over.
    bool text() {
        if (client_.textIs("opened")) return opened();
        if (client_.textIs("closed")) {
            const std::string why = client_.field("why");
            if (why == "quit") return fail("The program that kept the driver has ended.");
            console_.error("The driver stopped (" + why + "). Waiting until it runs again.\n");
            drawn_ = 0;
        }
        if (client_.textIs("error")) {
            if (client_.field("code") == "bad-command") {
                return fail("The driver has only " + std::to_string(names_.size()) + " inputs.");
            }
            return fail(whyNot(client_, task_.driver));
        }
        return true;
    }

    bool opened() {
        const core::json::Value* rate = client_.text().find("rate");
        const double newRate = rate ? rate->number : 0;
        names_ = channelNames(client_);
        console_.print("\"" + client_.field("driver") + "\": " + core::json::number(newRate) + " Hz, buffer " +
                       std::to_string(client_.number("buffer")) + ", latency " +
                       std::to_string(client_.number("latency")) + ", " + std::to_string(names_.size()) +
                       " inputs\n");
        expected_ = 0;
        any_ = false;
        const bool again = rate_ > 0;
        if (again && saving() && newRate != rate_) {
            return fail("The rate has changed, and one file has only one rate.");
        }
        rate_ = newRate;
        if (again) return true;  // the choice of channels stays as it was
        core::json::Writer listen;
        listen.text("do", "listen");
        if (!task_.channels.empty()) {
            std::string list;
            for (const uint32_t channel : task_.channels) list += (list.empty() ? "" : ",") + std::to_string(channel);
            listen.raw("channels", "[" + list + "]");
        }
        return client_.send(listen.done()) || fail("The connection ended.");
    }

    bool sound() {
        const core::SoundHead& head = client_.sound();
        if (!saving()) return levels(head);

        if (file_.mostFrames() == 0 &&
            !file_.create(task_.file, head.channels, static_cast<uint32_t>(std::lround(rate_)))) {
            const DWORD error = GetLastError();
            if (error == ERROR_FILE_EXISTS) return fail("This file is there already. It is not written over.");
            return fail("The file could not be made. " + core::windowsError(error));
        }
        // A hole becomes silence, so that the file keeps its time.
        uint64_t hole = any_ && head.first > expected_ ? head.first - expected_ : 0;
        missing_ += hole;
        any_ = true;
        expected_ = head.first + head.frames;

        uint64_t frames = head.frames;
        const auto wanted = task_.seconds > 0 ? static_cast<uint64_t>(std::llround(task_.seconds * rate_))
                                              : file_.mostFrames();
        const uint64_t most = std::min(wanted, file_.mostFrames());
        hole = std::min(hole, most - file_.frames());
        if (!file_.addSilence(hole)) return fail("The disk is full.");
        frames = std::min(frames, most - file_.frames());
        if (!file_.add(client_.samples(), frames)) return fail("The disk is full.");
        if (file_.frames() < most) return true;
        if (wanted > file_.mostFrames()) console_.error("The file is full. A WAV file holds 4 GB.\n");
        return false;
    }

    bool levels(const core::SoundHead& head) {
        peaks_.resize(head.channels, 0.0f);
        const uint8_t* at = client_.samples();
        for (uint32_t i = 0; i < head.frames; ++i) {
            for (uint32_t c = 0; c < head.channels; ++c, at += sizeof(float)) {
                float value = 0;
                std::memcpy(&value, at, sizeof value);
                const float size = std::fabs(value);
                if (size > peaks_[c]) peaks_[c] = size;
            }
        }
        counted_ += head.frames;
        const int lines = static_cast<int>(head.channels);
        const bool rewrite = console_.canRewrite(lines);
        if (counted_ < rate_ * (rewrite ? 0.1 : 1.0)) return true;
        counted_ = 0;

        if (rewrite) console_.goUp(drawn_);
        std::string table;
        for (uint32_t c = 0; c < head.channels; ++c) {
            // From -60 dB to full scale in 30 steps.
            const double level = peaks_[c] > 0 ? 20.0 * std::log10(static_cast<double>(peaks_[c])) : -60.0;
            const int bars = std::clamp(static_cast<int>(std::lround((level + 60.0) / 2.0)), 0, 30);
            char number[16] = {};
            std::snprintf(number, sizeof number, "%4u  ", static_cast<unsigned>(c + 1));
            table += number + decibels(peaks_[c]) + " dBFS  " + std::string(static_cast<size_t>(bars), '#') +
                     std::string(static_cast<size_t>(30 - bars), ' ') + "  " + (c < names_.size() ? names_[c] : "") +
                     "\n";
            peaks_[c] = 0;
        }
        if (!rewrite) table += "\n";
        console_.print(table);
        drawn_ = rewrite ? lines : 0;
        return true;
    }

    Console& console_;
    Client& client_;
    const Task& task_;
    std::vector<std::string> names_;
    double rate_ = 0;
    bool failed_ = false;

    core::WavFile file_;
    bool any_ = false;
    uint64_t expected_ = 0;
    uint64_t missing_ = 0;

    std::vector<float> peaks_;
    double counted_ = 0;
    int drawn_ = 0;
};

// play: sends a file ahead of the card until it has been heard.
class Player {
public:
    Player(Console& console, Client& client, const Task& task) : console_(console), client_(client), task_(task) {}

    int run() {
        std::string problem;
        if (!file_.open(task_.file, problem)) {
            fail(problem);
            return core::kFailed;
        }
        if (client_.next() != Client::Got::Text || !client_.textIs("hello")) return lostConnection();
        if (!client_.isTrue("plays")) {
            fail("The " APP_NAME " that runs is an older one and cannot play. Quit it first.");
            return core::kFailed;
        }
        const std::string open =
            core::json::Writer().text("do", "open").text("driver", task_.driver).raw("outputs", "true").done();
        if (!client_.send(open)) return lostConnection();
        for (;;) {
            const Client::Got got = client_.next();
            if (got == Client::Got::Ended) return client_.interrupted() ? end() : lostConnection();
            if (got == Client::Got::Text && !text()) return end();
            if (got == Client::Got::Position && !position()) return end();
        }
    }

private:
    int lostConnection() {
        if (!client_.interrupted()) fail(kConnectionEnded);
        return end();
    }

    int end() {
        if (began_) {
            char line[200] = {};
            std::snprintf(line, sizeof line, "%.1f seconds played.\n", static_cast<double>(heard_) / file_.rate());
            console_.print(line);
            if (breaks_ > 0) {
                console_.print("It was interrupted " + std::to_string(breaks_) +
                               (breaks_ == 1 ? " time" : " times") + ": the sound came too late.\n");
            }
        }
        return failed_ ? core::kFailed : core::kEndedWell;
    }

    bool fail(const std::string& words) {
        console_.error(words + "\n");
        failed_ = true;
        return false;
    }

    // A message. False: the work is over.
    bool text() {
        if (client_.textIs("opened")) return opened();
        if (client_.textIs("closed")) {
            const std::string why = client_.field("why");
            if (why == "quit") return fail("The program that kept the driver has ended.");
            console_.error("The driver stopped (" + why + "). Waiting until it runs again.\n");
        }
        if (client_.textIs("error")) {
            if (client_.field("code") == "no-outputs") {
                return fail(outputs_ == 0 ? "This card has no outputs."
                                          : "The card does not start with its outputs. Only its inputs can be used.");
            }
            return fail(whyNot(client_, task_.driver));
        }
        return true;
    }

    bool opened() {
        const core::json::Value* rate = client_.text().find("rate");
        const double cardRate = rate ? rate->number : 0;
        const core::json::Value* outputs = client_.text().find("outputs");
        outputs_ = outputs ? outputs->items.size() : 0;
        latency_ = client_.number("outputLatency");
        if (!client_.isTrue("playable")) {
            // The first time an error follows that says so.
            return !began_ || fail("The card has started without its outputs.");
        }
        // A card that measures its clock may name a rate that is a little off.
        if (std::fabs(cardRate - file_.rate()) > 0.0005 * cardRate) {
            return fail("The file has " + std::to_string(file_.rate()) + " Hz, and the card runs at " +
                        core::json::number(cardRate) + " Hz. " APP_NAME " does not change the rate of a sound.");
        }
        if (began_) return true;  // the choice stays, and the next position says where to go on

        std::vector<uint32_t> channels = task_.channels;
        for (uint32_t c = 0; task_.channels.empty() && c < file_.channels(); ++c) channels.push_back(c);
        // One channel may go to several outputs. Everything else has to fit.
        if (file_.channels() != 1 && channels.size() != file_.channels()) {
            return fail("The file has " + std::to_string(file_.channels()) + " channels, and --channels names " +
                        std::to_string(channels.size()) + ".");
        }
        for (const uint32_t channel : channels) {
            if (channel >= outputs_) return fail("The card has only " + std::to_string(outputs_) + " outputs.");
        }
        width_ = channels.size();
        console_.print("\"" + client_.field("driver") + "\": " + core::json::number(cardRate) + " Hz, buffer " +
                       std::to_string(client_.number("buffer")) + ", latency " + std::to_string(latency_) + ", " +
                       std::to_string(outputs_) + " outputs\n");
        began_ = true;
        std::string list;
        for (const uint32_t channel : channels) list += (list.empty() ? "" : ",") + std::to_string(channel);
        every_ = file_.rate() / 100;
        return client_.send(core::json::Writer()
                                .text("do", "play")
                                .raw("channels", "[" + list + "]")
                                .whole("every", every_)
                                .done()) ||
               fail(kConnectionEnded);
    }

    // The card says how far it is. False: all has been heard.
    bool position() {
        const core::Position& at = client_.position();
        // The first sound of a stream gets a little time to arrive, so that its beginning is heard.
        const uint64_t start = at.next + at.buffer + file_.rate() / 50;
        const auto next = static_cast<int64_t>(at.next);
        if (at.stream != stream_) {
            stream_ = at.stream;
            sent_ = start;
            file_.seek(heard_);
            first_ = static_cast<int64_t>(sent_) - static_cast<int64_t>(heard_);
        } else if (at.next > sent_ && !atEnd()) {
            // Too late. It goes on where it stopped, after a hole.
            ++breaks_;
            first_ += static_cast<int64_t>(start - sent_);
            sent_ = start;
        }
        if (next > first_) heard_ = std::min(static_cast<uint64_t>(next - first_), file_.frames());
        if (atEnd()) return at.next < sent_ + latency_;

        const uint64_t until = at.next + at.buffer + every_ + file_.rate() / 5;
        while (sent_ < until && !atEnd()) {
            const auto frames = static_cast<size_t>(std::min<uint64_t>(until - sent_, 4096));
            samples_.resize(frames * file_.channels());
            const size_t got = file_.read(samples_.data(), frames);
            if (got == 0) return fail("The file could not be read any further.");
            if (width_ != file_.channels()) {  // one channel for several outputs
                spread_.clear();
                for (size_t i = 0; i < got; ++i) spread_.insert(spread_.end(), width_, samples_[i]);
            }
            core::PlayHead head;
            head.stream = stream_;
            head.frames = static_cast<uint32_t>(got);
            head.channels = static_cast<uint32_t>(width_);
            head.set = 1;  // there was only one `play`
            head.first = sent_;
            if (!client_.play(head, width_ != file_.channels() ? spread_.data() : samples_.data())) {
                return client_.interrupted() ? false : fail(kConnectionEnded);
            }
            sent_ += got;
        }
        return true;
    }

    // All of the file has been sent.
    bool atEnd() const { return static_cast<uint64_t>(static_cast<int64_t>(sent_) - first_) >= file_.frames(); }

    Console& console_;
    Client& client_;
    const Task& task_;
    bool failed_ = false;
    bool began_ = false;

    core::WavSource file_;
    size_t outputs_ = 0;
    size_t width_ = 0;      // so many of them are played on
    uint64_t latency_ = 0;
    uint32_t every_ = 0;
    uint32_t stream_ = 0;
    int64_t first_ = 0;     // the number of the card at which the file begins; below 0 when opened again
    uint64_t sent_ = 0;     // the number after the last frame that was sent
    uint64_t heard_ = 0;    // so many frames of the file are out
    uint64_t breaks_ = 0;
    std::vector<float> samples_;
    std::vector<float> spread_;
};

int listDrivers(Console& console) {
    const core::DriverList list = core::RegistryDrivers().list();
    if (list.names.empty()) console.error("No driver is installed.\n");
    std::string lines;
    for (const std::string& name : list.names) lines += name + "\n";
    console.print(lines);
    return core::kEndedWell;
}

int work(Console& console, const Task& task, const std::wstring& folder) {
    // When the program runs already it has the card, so this is one more reader of it. Else
    // the driver is opened here, behind a pipe of its own that only this process knows.
    const std::wstring pipe = L"\\\\.\\pipe\\" APP_SHORT_NAME_W L"-1";
    Client client;
    std::unique_ptr<core::Server> server;
    std::shared_ptr<core::Log> log;
    if (!client.connect(pipe)) {
        if (GetLastError() == ERROR_PIPE_BUSY) {
            console.error(APP_NAME " runs already and has as many readers as it can have.\n");
            return core::kFailed;
        }
        log = std::make_shared<core::Log>(folder);
        log->add("The command line opens a driver.");
        core::ServerOptions options;
        options.pipe = pipe + L"-" + std::to_wstring(GetCurrentProcessId());
        options.program = APP_NAME;
        options.version = APP_VERSION;
        options.source = std::make_shared<core::RegistryDrivers>();
        options.log = log;
        server = std::make_unique<core::Server>(options);
        if (server->start() != core::Server::Started::Yes || !client.connect(options.pipe)) {
            console.error("The program could not start. " + core::windowsError(GetLastError()) + "\n");
            return core::kFailed;
        }
    }
    interrupted = &client;
    SetConsoleCtrlHandler(onInterrupt, TRUE);
    int code = task.play ? Player(console, client, task).run() : Worker(console, client, task).run();
    client.finished();
    SetConsoleCtrlHandler(onInterrupt, FALSE);
    if (server) {
        const core::DriverInfo info = server->status().info;
        for (size_t i = 0; !task.play && i < info.channels.size(); ++i) {
            if (!info.channels[i].supported) {
                console.error("Input " + std::to_string(i + 1) +
                              " is silent: this program cannot read its sample format.\n");
            }
        }
        server->stop();
        if (server->driverHangs()) {
            console.error("The driver does not come back.\n");
            code = core::kDriverHung;
        }
    }
    if (log) log->flush(1000);
    return code;
}

}  // namespace

bool isCommand(const std::wstring& word) {
    for (const wchar_t* known : {L"list", L"levels", L"save", L"play", L"help", L"--help", L"-h", L"/?"}) {
        if (word == known) return true;
    }
    return false;
}

int runCommand(const std::vector<std::wstring>& words, const std::wstring& folder) {
    Console console;
    const bool known = !words.empty() && isCommand(words[0]);
    if (known && words[0] == L"list" && words.size() == 1) return listDrivers(console);
    Task task;
    const bool opens = known && (words[0] == L"levels" || words[0] == L"save" || words[0] == L"play");
    if (opens && readTask(words, task)) return work(console, task, folder);
    if (known && !opens && words[0] != L"list") {
        console.print(usage());
        return core::kEndedWell;
    }
    console.error(usage());
    return core::kWrongCommand;
}

}  // namespace app
