// SPDX-License-Identifier: CC0-1.0

// A small player. It opens a driver with its outputs and plays a quiet tone on the first
// two of them for five seconds.
//
//     example_player NAME "driver name"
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

// Kind, length and what follows, in one write.
static bool sendMessage(const char* kind, const void* head, size_t headBytes, const void* body, size_t bodyBytes) {
    const auto length = static_cast<uint32_t>(headBytes + bodyBytes);
    std::vector<char> message(8 + length);
    std::memcpy(message.data(), kind, 4);
    std::memcpy(message.data() + 4, &length, 4);  // little endian, like every Windows computer
    if (headBytes > 0) std::memcpy(message.data() + 8, head, headBytes);
    if (bodyBytes > 0) std::memcpy(message.data() + 8 + headBytes, body, bodyBytes);
    DWORD count = 0;
    return WriteFile(pipeHandle, message.data(), static_cast<DWORD>(message.size()), &count, nullptr) != 0;
}

static bool sendText(const std::string& json) { return sendMessage("TEXT", nullptr, 0, json.data(), json.size()); }

// What a POS1 says, and the head of an OUT1.
struct Position {
    uint32_t stream, buffer;
    uint64_t next;
    int64_t time;
};
struct PlayHead {
    uint32_t stream, frames, channels, set;
    uint64_t first;
};
static_assert(sizeof(Position) == 24 && sizeof(PlayHead) == 24);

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

// The number behind a name in the JSON text.
static double numberIn(const std::string& text, const std::string& name) {
    const size_t at = text.find("\"" + name + "\":");
    return at == std::string::npos ? 0 : std::strtod(text.c_str() + at + name.size() + 3, nullptr);
}

int main() {
    int count = 0;
    wchar_t** words = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!words || count < 3) {
        std::puts("example_player NAME \"driver name\"");
        return 2;
    }
    const std::wstring name = L"\\\\.\\pipe\\" + std::wstring(words[1]) + L"-1";
    pipeHandle = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (pipeHandle == INVALID_HANDLE_VALUE) {
        std::puts("The program does not run.");
        return 1;
    }
    SetConsoleOutputCP(CP_UTF8);
    sendText(R"({"do":"open","outputs":true,"driver":)" + quoted(utf8(words[2])) + "}");

    double rate = 48000;
    uint32_t every = 480;
    uint32_t set = 0;
    uint32_t stream = 0;
    uint64_t sent = 0;     // the number after the last frame that was sent
    double seconds = 0;
    char kind[4];
    uint32_t length = 0;
    std::vector<char> body;
    while (seconds < 5 && readAll(kind, 4) && readAll(&length, 4) && length <= 16u * 1024 * 1024) {
        body.resize(length);
        if (!readAll(body.data(), length)) break;
        if (std::memcmp(kind, "TEXT", 4) == 0) {
            const std::string text(body.begin(), body.end());
            std::puts(text.c_str());
            const auto is = [&](const char* what) {
                return text.find("\"is\":\"" + std::string(what) + "\"") != std::string::npos;
            };
            if (is("error")) break;
            // Without `playable` an error follows that says why.
            if (is("opened") && text.find("\"playable\":true") != std::string::npos) {
                rate = numberIn(text, "rate");
                every = static_cast<uint32_t>(rate / 100);
                // The choice stays when the driver is opened again, so this could be left out then.
                sendText(R"({"do":"play","channels":[0,1],"every":)" + std::to_string(every) + "}");
            }
            if (is("playing")) set = static_cast<uint32_t>(numberIn(text, "set"));
        } else if (std::memcmp(kind, "POS1", 4) == 0 && length >= sizeof(Position)) {
            Position position{};
            std::memcpy(&position, body.data(), sizeof position);
            if (position.stream != stream) {
                stream = position.stream;  // the numbers begin anew
                sent = position.next;
            }
            if (position.next > sent) {
                std::printf("%llu frames came too late\n", static_cast<unsigned long long>(position.next - sent));
                sent = position.next;
            }
            // For the next buffer, until the next position comes, and for the way there.
            const uint64_t until = position.next + position.buffer + every + static_cast<uint64_t>(rate * 0.005);
            if (until <= sent) continue;
            PlayHead head{stream, static_cast<uint32_t>(until - sent), 2, set, sent};
            std::vector<float> samples;
            for (uint64_t n = sent; n < until; ++n) {
                const auto sample = static_cast<float>(0.1 * std::sin(6.283185307179586 * 440 * static_cast<double>(n) / rate));
                samples.push_back(sample);
                samples.push_back(sample);
            }
            if (!sendMessage("OUT1", &head, sizeof head, samples.data(), samples.size() * sizeof(float))) break;
            sent = until;
            seconds += head.frames / rate;
        }
        // A kind that is not known is passed over.
    }
    // What was sent ahead is not played any more: the tone goes down at once, without a crack.
    CloseHandle(pipeHandle);
    LocalFree(words);
    return seconds < 5 ? 1 : 0;
}
