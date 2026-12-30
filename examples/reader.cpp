// SPDX-License-Identifier: CC0-1.0

// A small reader. It opens a driver, listens to its first two inputs and shows their
// levels once a second.
//
//     example_reader NAME                   shows the drivers
//     example_reader NAME "driver name"     shows the levels
//
// NAME is the first part of the pipe's name: \\.\pipe\NAME-1
//
// To stay short it looks for words in the JSON text. A real program uses a JSON library.

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static HANDLE pipeHandle = INVALID_HANDLE_VALUE;

static bool readAll(void* to, size_t count) {
    auto* at = static_cast<char*>(to);
    while (count > 0) {
        DWORD got = 0;
        if (!ReadFile(pipeHandle, at, static_cast<DWORD>(count), &got, nullptr)) return false;
        at += got;
        count -= got;
    }
    return true;
}

static bool sendText(const std::string& json) {
    std::string message = "TEXT";
    const auto length = static_cast<uint32_t>(json.size());
    message.append(reinterpret_cast<const char*>(&length), 4);  // little endian, like every Windows computer
    message += json;
    DWORD count = 0;
    return WriteFile(pipeHandle, message.data(), static_cast<DWORD>(message.size()), &count, nullptr) != 0;
}

struct Message {
    char kind[4];
    std::vector<char> body;
};

static bool readMessage(Message& message) {
    uint32_t length = 0;
    if (!readAll(message.kind, 4) || !readAll(&length, 4) || length > 16u * 1024 * 1024) return false;
    message.body.resize(length);
    return readAll(message.body.data(), length);
}

struct SoundHead {
    uint32_t stream, frames, channels, set;
    uint64_t first;
    int64_t time;
};
static_assert(sizeof(SoundHead) == 32);

static std::string quoted(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + "\"";
}

static std::string utf8(const wchar_t* text) {
    const int length = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(std::max(length, 1)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), length, nullptr, nullptr);
    out.pop_back();
    return out;
}

int main() {
    int count = 0;
    wchar_t** words = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!words || count < 2) {
        std::puts("example_reader NAME [\"driver name\"]");
        return 2;
    }
    const std::wstring name = L"\\\\.\\pipe\\" + std::wstring(words[1]) + L"-1";
    pipeHandle = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (pipeHandle == INVALID_HANDLE_VALUE) {
        std::puts("The program does not run.");
        return 1;
    }
    SetConsoleOutputCP(CP_UTF8);

    if (count < 3) {
        sendText(R"({"do":"list"})");
    } else {
        sendText(R"({"do":"open","driver":)" + quoted(utf8(words[2])) + "}");
    }

    double rate = 48000;
    double seconds = 0;
    uint64_t next = 0;
    float peaks[2] = {};
    Message message;
    while (readMessage(message)) {
        if (std::memcmp(message.kind, "TEXT", 4) == 0) {
            const std::string text(message.body.begin(), message.body.end());
            std::puts(text.c_str());
            const auto is = [&](const char* what) {
                return text.find("\"is\":\"" + std::string(what) + "\"") != std::string::npos;
            };
            if (is("list") || is("error")) break;
            if (is("opened")) {
                next = 0;
                const size_t at = text.find("\"rate\":");
                if (at != std::string::npos) rate = std::strtod(text.c_str() + at + 7, nullptr);
                // The choice stays when the driver is opened again, so this could be left out then.
                sendText(R"({"do":"listen","channels":[0,1]})");
            }
        } else if (std::memcmp(message.kind, "SND1", 4) == 0 && message.body.size() >= sizeof(SoundHead)) {
            SoundHead head{};
            std::memcpy(&head, message.body.data(), sizeof head);
            if (message.body.size() < sizeof head + uint64_t{head.frames} * head.channels * 4) break;
            if (next != 0 && head.first > next) {
                std::printf("%llu frames are missing\n", static_cast<unsigned long long>(head.first - next));
            }
            next = head.first + head.frames;
            const char* at = message.body.data() + sizeof head;
            for (uint32_t i = 0; i < head.frames; ++i) {
                for (uint32_t c = 0; c < head.channels; ++c, at += 4) {
                    float sample = 0;
                    std::memcpy(&sample, at, 4);
                    if (c < 2) peaks[c] = std::max(peaks[c], std::fabs(sample));
                }
            }
            seconds += head.frames / rate;
            if (seconds >= 1) {
                std::printf("%7.1f dBFS  %7.1f dBFS\n", 20 * std::log10(peaks[0] + 1e-10), 20 * std::log10(peaks[1] + 1e-10));
                std::fflush(stdout);
                seconds = 0;
                peaks[0] = peaks[1] = 0;
            }
        }
        // A kind that is not known is passed over.
    }
    CloseHandle(pipeHandle);
    LocalFree(words);
    return 0;
}
