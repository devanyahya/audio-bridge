# The format, version 1

Audio Bridge opens a sound card through its ASIO® driver and hands its inputs to other programs on the same computer. This page is all a program needs to read them.

This page and the examples are given to everybody under [CC0 1.0](examples/LICENSE-CC0): use them in any program, open or closed, without asking and without naming anybody. Audio Bridge itself is under the GNU General Public License, version 3.

## The connection

- A named pipe, `\\.\pipe\AudioBridge-1`, in byte mode. The number is the version of the format.
- Only programs of the same Windows user can open it: Windows refuses other users, and programs on other computers. Audio Bridge creates the pipe only when it is the first to have that name, and does not start otherwise, so no other program can stand in its place.
- Both programs may run with or without administrator rights. The pipe belongs to the user also when Audio Bridge runs as administrator, and its integrity label is medium, so a reader without those rights can write to it.
- Each reader has a connection of its own. Up to 16 at once.
- When the pipe is not there, Audio Bridge does not run. It is started by its user, or by a reader with `AudioBridge serve`: then it has no window, and ends by itself 30 seconds after the last reader has left. A reader that does not start it tries again every few seconds.

## Messages

Both ways, one after the other, all numbers little endian:

| Bytes | |
|---|---|
| 4 | kind: `TEXT` or `SND1`, as ASCII letters |
| 4 | length of what follows, unsigned: at most 64 KiB for `TEXT`, 16 MiB for `SND1` |
| n | what follows |

A reader passes over kinds it does not know. A message announced longer than this, or bytes that make no sense, end this one connection. The others go on.

### TEXT

One JSON object in UTF-8. A reader sends commands in `do`, the program answers and reports in `is`. An answer has the `id` of its command when there was one. Names not known are passed over on both sides.

| Command | What it does | Answer |
|---|---|---|
| `{"do":"list"}` | the drivers installed; none is loaded for it | `{"is":"list","drivers":["…"]}` |
| `{"do":"open","driver":"…"}` | opens the driver, or joins when it is open already | `opened`, or `error` |
| `{"do":"listen","channels":[0,1]}` | sound of these channels from now on; without `channels` all of them; an empty list stops it | `{"is":"listening","set":3,"channels":[0,1]}` |
| `{"do":"panel"}` | the driver's own settings window | `{"is":"panel"}`, or `error` |
| `{"do":"reopen"}` | closes the driver and opens it again, for every reader | `opened`, or `error` |
| `{"do":"close"}` | this reader needs the driver no more | `{"is":"left"}` |
| `{"do":"status"}` | how things stand | `opened` or `closed` |

The choice of `listen` and its `set` stay until the next `listen` of this reader, also when the driver was closed and opened again.

A frame is one sample of every channel. All lengths on this page are in frames, unless they say bytes.

What the program says by itself:

| Message | When |
|---|---|
| `{"is":"hello","format":1,"program":"Audio Bridge","version":"1.0"}` | first of all, on every connection |
| `{"is":"opened","driver":"…","stream":7,"rate":48000,"buffer":256,"latency":312,"channels":[{"name":"In 1"},…]}` | the driver runs, also after it was opened again; `buffer` and `latency` are in frames |
| `{"is":"closed","driver":"…","why":"left"}` | the driver runs no more; `why` is one of `left` (nobody needs it), `reopen`, `reset` (the driver asked), `rate`, `gone`, `quit` |
| `{"is":"lost","where":"card","frames":480}` | sound is missing: `card` before it came here, `reader` because this reader was too slow |
| `{"is":"error","code":"in-use","text":"…"}` | a command could not be done |

Codes of `error`: `unknown-driver`, `other-driver` (Audio Bridge has another driver open, its name is in `driver`), `in-use` (the driver does not start, mostly because another program has the card), `failed` (`text` has the driver's own words, or says that it did not answer), `not-open`, `no-panel`, `bad-command`. `code` is made for programs, `text` for people who look for a fault: a reader shows its own words, not `text` as it is.

After `gone`, `reset` and `rate` the program opens the driver again by itself, after `gone` every three seconds, as long as a reader needs it. When `open` itself ends in an error nothing is tried again: the reader asks once more when it likes.

A driver may hang while it is loaded or opened. After 10 seconds the answer is `failed`. `list`, `status` and the other readers go on meanwhile.

### SND1

| Bytes | |
|---|---|
| 4 | `stream`, unsigned: goes up each time the driver is opened, as in `opened` |
| 4 | `frames`, unsigned |
| 4 | `channels`, unsigned: as many as in `listening`, in that order |
| 4 | `set`, unsigned: the choice of channels this sound belongs to, as in `listening`; goes up with every `listen` of this reader |
| 8 | `first`, unsigned: number of the first frame since the driver was opened |
| 8 | `time`, signed: when the first frame was handed over by the driver, in units of 100 ns of Windows' performance counter |
| frames × channels × 4 | the samples, 32 bit float, frame by frame |

- One message is one buffer of the driver. Full scale is 1.0. Nothing is changed: no volume, no other rate.
- `first` tells a hole from silence. When it is more than the last `first` plus `frames`, that many frames are missing.
- `time` is for keeping step with another clock. The card's rate is never exactly the one it says.
- A reader that takes nothing for half a second loses the oldest sound. The others and the card do not wait for it.

## One driver at a time

The first reader that opens a driver decides. Others may join it, and get `other-driver` when they ask for another one. The driver is closed when the last reader has left and the program's own window does not show it.

## An example

1. Connect, read `hello`.
2. Send `{"do":"list"}`, choose a driver.
3. Send `{"do":"open","driver":"…"}`, read `opened`.
4. Send `{"do":"listen","channels":[0,1]}`, then read `SND1` until you have enough.

ASIO is a registered trademark of Steinberg Media Technologies GmbH.
