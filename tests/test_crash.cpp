// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// A driver that takes the program down. Tried with a copy of this program, which is then
// looked at from outside as those who start the program see it.

#include <string>
#include <vector>

#include "bench.h"
#include "check.h"
#include "core/crash.h"
#include "core/log.h"
#include "dll_driver.h"
#include "pipe_reader.h"

namespace {

constexpr wchar_t kNote[] = L"\\driver-in-use.txt";

struct Case {
    const wchar_t* word;
    Plan::Trouble trouble;
};
constexpr Case kCases[] = {
    {L"create", Plan::Trouble::CreateCrashes},
    {L"init", Plan::Trouble::InitCrashes},
    {L"start", Plan::Trouble::StartCrashes},
    {L"hang", Plan::Trouble::InitHangs},
    {L"none", Plan::Trouble::None},
};

// The exit code, or 0xFFFFFFFF when it does not end.
DWORD runChild(const wchar_t* what, const TestFolder& folder, const std::function<void(PipeReader&)>& talk) {
    const std::wstring pipe = testPipe();
    std::wstring line = L"\"" + besideThisProgram(L"core_tests.exe") + L"\" --child " + what + L" \"" + folder.path +
                        L"\" " + pipe;
    STARTUPINFOW start{};
    start.cb = sizeof start;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &start,
                        &process)) {
        return 0xFFFFFFFF;
    }
    {
        PipeReader reader(pipe);
        CHECK(reader.connected());
        CHECK(reader.hears("hello"));
        talk(reader);
    }
    DWORD code = 0xFFFFFFFF;
    if (WaitForSingleObject(process.hProcess, 20'000) == WAIT_OBJECT_0) {
        GetExitCodeProcess(process.hProcess, &code);
    } else {
        TerminateProcess(process.hProcess, 99);
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return code;
}

}  // namespace

// What the program does, without its window: it ends when the reader has left.
int childMain(const std::vector<std::wstring>& words) {
    if (words.size() != 3) return 50;
    auto log = std::make_shared<core::Log>(words[1]);
    auto note = std::make_shared<core::DriverNote>(words[1] + kNote);
    core::watchForCrashes(log->file());
    const auto drivers = std::make_shared<FakeDrivers>();
    const std::shared_ptr<Plan> plan = drivers->add("Wild card");
    for (const Case& one : kCases) {
        if (words[0] == one.word) plan->trouble = one.trouble;
    }
    core::ServerOptions options;
    options.pipe = words[2];
    options.source = drivers;
    options.log = log;
    options.note = note;
    options.answerTime = 300;
    core::Server server(options);
    if (server.start() != core::Server::Started::Yes) return 51;
    // Asked of the log: a reader may come and go faster than anybody looks at the status.
    const bool left = soon([&] { return log->text().find("Reader 1 has left.") != std::string::npos; }, 20'000);
    server.stop();
    note->clearAll();
    log->flush(1000);
    return left ? server.exitCode() : 52;
}

TEST(crash_of_a_driver_ends_the_program) {
    for (const Case& one : kCases) {
        if (one.trouble == Plan::Trouble::None || one.trouble == Plan::Trouble::InitHangs) continue;
        const TestFolder folder;
        const DWORD code = runChild(one.word, folder, [](PipeReader& reader) {
            reader.send(R"({"do":"open","driver":"Wild card"})");
            CHECK(reader.ended());  // at once, not after the ten seconds of a driver that hangs
        });
        CHECK(code == core::kCrashed);

        // The next start finds out who it was.
        core::DriverNote note(folder.path + kNote);
        const std::vector<std::string> last = note.takeLast();
        CHECK(last == std::vector<std::string>({"The driver \"Wild card\" was being opened."}));
        CHECK(note.takeLast().empty());

        const std::string text = core::Log(folder.path).text();
        CHECK(text.find("Opening \"Wild card\".") != std::string::npos);
        CHECK(text.find("Crash: exception C0000005 in core_tests.exe") != std::string::npos);
    }
}

TEST(crash_none_ends_well) {
    const TestFolder folder;
    const std::wstring note = folder.path + kNote;
    const DWORD code = runChild(L"none", folder, [&](PipeReader& reader) {
        CHECK(reader.asks(R"({"do":"open","driver":"Wild card"})", "opened"));
        CHECK(GetFileAttributesW(note.c_str()) != INVALID_FILE_ATTRIBUTES);  // the note stands there meanwhile
    });
    CHECK(code == core::kEndedWell);
    CHECK(GetFileAttributesW(note.c_str()) == INVALID_FILE_ATTRIBUTES);
}

TEST(crash_a_driver_that_hangs_for_good_is_no_good_end) {
    const TestFolder folder;
    const DWORD code = runChild(L"hang", folder, [](PipeReader& reader) {
        CHECK(reader.asks(R"({"do":"open","driver":"Wild card"})", "error"));
        CHECK(reader.field("code") == "failed");
        CHECK(reader.asks(R"({"do":"status"})", "closed"));  // the program itself goes on
    });
    CHECK(code == core::kDriverHung);
    const std::string text = core::Log(folder.path).text();
    CHECK(text.find("did not answer") != std::string::npos);
    CHECK(text.find("has never come back") != std::string::npos);
}

TEST(crash_note) {
    const TestFolder folder;
    const std::wstring file = folder.path + kNote;
    {
        core::DriverNote note(file);
        CHECK(note.takeLast().empty());
        note.set(1, "A", "was being opened");
        note.set(2, "B\nC", "was open");
        note.set(1, "A", "was being closed");
    }
    {
        core::DriverNote note(file);
        CHECK(note.takeLast() ==
              std::vector<std::string>({"The driver \"B C\" was open.", "The driver \"A\" was being closed."}));
        note.set(1, "A", "was open");
        note.set(2, "B", "was open");
        note.clear(1);
        note.clear(2);
    }
    CHECK(GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES);
}
