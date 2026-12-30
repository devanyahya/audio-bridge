# Audio Bridge by AwanCerah

Opens your sound card through its ASIO® driver.

Version 0.9.0, Beta.

![ASIO Compatible, a trademark of Steinberg](trademark/asio-compatible.png)

Audio Bridge opens a sound card through its ASIO® driver and hands its inputs to any program on the same computer, over a local pipe with a [simple format](FORMAT.md). It is for programs that cannot open such a driver themselves, and for looking at what a card gives.

Free software under the GNU General Public License, version 3. Windows 10 (version 2004) or later, 64-bit.

## By itself

- Lists the drivers installed. A driver is loaded only when you pick it.
- Shows the level of every input channel, the rate, the buffer and the latency.
- Opens the driver's own settings window.
- Starts with Windows when you want it: a tick in its window.

On the command line:

    AudioBridge list
    AudioBridge levels "driver name"
    AudioBridge save "driver name" sound.wav --channels 1,2 --seconds 10

## Started by another program

    AudioBridge serve

runs without a window and without a notification icon, for programs that start it themselves. It opens the pipe and serves them as [FORMAT.md](FORMAT.md) says. It ends by itself 30 seconds after the last reader has left, also when none came in the first 30 seconds. It does not matter from which folder it is started, or with which rights.

Audio Bridge runs only once. When two users are logged on to the same computer, only the first of them can run it. When it runs already for the same user, `serve` ends at once with exit code 0, and a start by hand shows the window of the one that runs. While that window is open, or the tick "Start with Windows" is set, it does not end by itself.

The exit code is 0 only when it ended as it should: nobody read any more, it ran already, or its user quit it. Everything else has another code, above all when a driver took it down or never came back. Whoever started it can decide by that whether to try again.

| Code | |
|---|---|
| 0 | ended as it should |
| 1 | could not start, or could not do what the command line asked |
| 2 | the command line makes no sense |
| 3 | ended, but a driver never came back |
| 4 | a crash, mostly inside a driver |
| any other | Windows ended it |

## For other programs

Any program of the same user can read the sound, several at once. [FORMAT.md](FORMAT.md) says all there is to know. `examples/` has a small reader in C++ and one in Python. That page and the examples are under CC0 1.0, so anybody may use them in any program, open or closed.

## When something goes wrong

Audio Bridge keeps a small log in `%LOCALAPPDATA%\Audio Bridge`: which drivers it found or left out and why, each opening and closing, holes in the sound, and errors in the driver's own words. There is no sound in it and no name of a user. Two buttons in the window open and copy it.

A driver runs inside Audio Bridge. When a driver crashes, Audio Bridge does not go on, because nobody knows what else is broken by then. It ends, and at the next start the log names the driver.

## What it does not do

- No outputs: it reads the card and plays nothing.
- No volume, no mixing, no change of the rate.
- One driver at a time.
- No network. Nothing leaves the computer.

## Building

It is built with MinGW-w64: GCC 16.2.0 for UCRT64 from MSYS2, with CMake 4.5.1 and Ninja 1.13.2.

    cmake -B build -G Ninja
    cmake --build build

`cmake --build build --target zip` packs the program with its pages and licences. `ctest` in the folder `build` runs the tests.

The files of the ASIO SDK that are needed are in `asio/`, with their licence.

## Licence

Copyright © 2026 CV. Atha Media Prima. Audio Bridge is free software: you can redistribute it and modify it under the terms of the GNU General Public License, version 3. It comes without any warranty. FORMAT.md and `examples/` are under [CC0 1.0](examples/LICENSE-CC0) instead. The full text is in [LICENSE](LICENSE).

It uses the ASIO SDK of Steinberg under the same licence (GPL version 3). The exe also has parts of the MinGW-w64 and GCC runtime libraries in it; their notices are in [NOTICES.txt](NOTICES.txt).

ASIO is a registered trademark of Steinberg Media Technologies GmbH. The ASIO Compatible logo in `trademark/` is Steinberg's own artwork. It is not under the GNU General Public License.
