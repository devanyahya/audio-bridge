# The format, version 1

Audio Bridge opens a sound card through its ASIO® driver, hands its inputs to other programs on the same computer and plays what they send on its outputs. This page is all a program needs for both.

This page and the examples are given to everybody under [CC0 1.0](examples/LICENSE-CC0): use them in any program, open or closed, without asking and without naming anybody. Audio Bridge itself is under the GNU General Public License, version 3.

## The connection

- A named pipe, `\\.\pipe\AudioBridge-1`, in byte mode. The number is the version of the format.
- Only programs of the same Windows user can open it: Windows refuses other users, and programs on other computers. Audio Bridge creates the pipe only when it is the first to have that name, and does not start otherwise, so no other program can stand in its place.
- Both programs may run with or without administrator rights. The pipe belongs to the user also when Audio Bridge runs as administrator, and its integrity label is medium, so a reader without those rights can write to it.
- Each reader has a connection of its own. Up to 16 at once. A program that plays is a reader as well on this page, and one connection can do both.
- The outputs came with version 0.10.0. Its `hello` says `"plays":true`, older ones say nothing of it and answer `play` with `bad-command`. Everything else is as it was: who does not ask for outputs gets nothing he did not get before, but for a few names more in messages he knows.
- When the pipe is not there, Audio Bridge does not run. It is started by its user, or by a reader with `AudioBridge serve`: then it has no window, and ends by itself 30 seconds after the last reader has left. A reader that does not start it tries again every few seconds.

## Messages

Both ways, one after the other, all numbers little endian:

| Bytes | |
|---|---|
| 4 | kind: `TEXT`, `SND1`, `POS1` or `OUT1`, as ASCII letters |
| 4 | length of what follows, unsigned: at most 64 KiB for `TEXT`, 16 MiB for the others |
| n | what follows |

A reader passes over kinds it does not know. A message announced longer than this, or bytes that make no sense, end this one connection. The others go on.

### TEXT

One JSON object in UTF-8. A reader sends commands in `do`, the program answers and reports in `is`. An answer has the `id` of its command when there was one. Names not known are passed over on both sides.

| Command | What it does | Answer |
|---|---|---|
| `{"do":"list"}` | the drivers installed; none is loaded for it | `{"is":"list","drivers":["…"]}` |
| `{"do":"open","driver":"…"}` | opens the driver, or joins when it is open already | `opened`, or `error` |
| `{"do":"open","driver":"…","outputs":true}` | the same, with its outputs: see [Outputs](#outputs) | `opened`, or `error` |
| `{"do":"listen","channels":[0,1]}` | sound of these channels from now on; without `channels` all of them; an empty list stops it | `{"is":"listening","set":3,"channels":[0,1]}` |
| `{"do":"play","channels":[0,1],"every":480}` | plays on these outputs from now on, see [Outputs](#outputs); `channels` must be there; an empty list stops it | `{"is":"playing","set":1,"channels":[0,1]}` |
| `{"do":"panel"}` | the driver's own settings window | `{"is":"panel"}`, or `error` |
| `{"do":"reopen"}` | closes the driver and opens it again, for every reader | `opened`, or `error` |
| `{"do":"close"}` | this reader needs the driver no more | `{"is":"left"}` |
| `{"do":"status"}` | how things stand | `opened` or `closed` |

The choice of `listen` and its `set` stay until the next `listen` of this reader, also when the driver was closed and opened again. So do those of `play`, with a `set` of their own.

A frame is one sample of every channel. All lengths on this page are in frames, unless they say bytes.

What the program says by itself:

| Message | When |
|---|---|
| `{"is":"hello","format":1,"program":"Audio Bridge","version":"0.10.0","plays":true}` | first of all, on every connection |
| `{"is":"opened","driver":"…","stream":7,"rate":48000,"buffer":256,"latency":312,"channels":[{"name":"In 1"},…],"outputs":[{"name":"Out 1"},…],"playable":true,"outputLatency":480}` | the driver runs, also after it was opened again; `buffer` and the two latencies are in frames. `outputs` are those of the card, also while they are not open. `playable`: they are open, and `outputLatency` is there only then |
| `{"is":"closed","driver":"…","why":"left"}` | the driver runs no more; `why` is one of `left` (nobody needs it), `reopen`, `reset` (the driver asked), `rate`, `gone`, `quit` |
| `{"is":"lost","where":"card","frames":480}` | sound is missing: `card` before it came here, `reader` because this reader was too slow |
| `{"is":"error","code":"in-use","text":"…"}` | a command could not be done |

Codes of `error`: `unknown-driver`, `other-driver` (Audio Bridge has another driver open, its name is in `driver`), `in-use` (the driver does not start, mostly because another program has the card), `failed` (`text` has the driver's own words, or says that it did not answer), `not-open`, `no-panel`, `no-outputs` (the card has none, does not start with them, or nobody has asked for them), `bad-command`. `code` is made for programs, `text` for people who look for a fault: a reader shows its own words, not `text` as it is.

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

## Outputs

A driver gets all its buffers at once, for inputs and outputs, and only while it stands still. So:

- Who wants to play opens the driver with `"outputs":true`. Then all outputs of the card are open until the driver is closed. Any number of readers can play from then on, each on the channels it likes, without a break for anybody.
- When the driver runs already without outputs, it is stopped for a moment and started with them. The driver stays loaded meanwhile. Every reader gets `closed` with `reopen` and then `opened`, as with `reopen`, and frames are counted anew. Who reads inputs and knows that outputs will be wanted says `"outputs":true` as well, and there is no such break.
- When the card does not start with its outputs, it is started again with the inputs alone. Every reader gets `opened` with `"playable":false`, and the one who asked gets `no-outputs` after it. That is not tried again until the driver was closed or somebody sent `reopen`: each try is a break for those who listen.
- `no-outputs` is then the answer to `open` and has its `id`, but the reader has the driver open all the same. With a card that has no outputs it is the same, only that nothing is stopped for it.
- When the last one who plays has left, the outputs stay open and silent as long as the driver runs.
- When the driver is opened again, whatever the reason, its outputs are opened too if a reader that is still there has asked for them or plays.
- A card that has only outputs cannot be opened without `"outputs":true`: the answer is `failed`. While the driver's settings window is open, outputs cannot be added: this is `failed` too.
- Of more than 512 outputs only the first 512 are there. When the names of very many channels are too long for one message, the outputs have their number as a name.

Frames are counted for outputs as for inputs: the buffer a driver wants filled has the same number as the one it hands over in the same moment. The card says how far it is, and the player sends what is next:

### POS1

To who plays, as long as the outputs are open: once after `playing` or `opened`, then with the driver's buffers, but not more often than once in `every` frames. Without `every`, or when it is 0, with each buffer. Before the first buffer `next` is 0 and `time` is when the driver was started.

| Bytes | |
|---|---|
| 4 | `stream`, unsigned, as in `SND1` |
| 4 | `buffer`, unsigned: frames of one buffer of the driver |
| 8 | `next`, unsigned: number of the first frame that can still be reached |
| 8 | `time`, signed: when the driver wanted the buffer before that one, in units of 100 ns of Windows' performance counter |

A player that does not read fast enough gets the newest only: no `POS1` is sent before the last one was read.

When the card has lost sound, `next` jumps ahead as `first` in `SND1` does. What was sent for the numbers left out is not played.

### OUT1

From who plays.

| Bytes | |
|---|---|
| 4 | `stream`, unsigned, as in `POS1` |
| 4 | `frames`, unsigned |
| 4 | `channels`, unsigned: as many as in `playing`, in that order |
| 4 | `set`, unsigned: as in `playing`; sound of another set or another `stream` is passed over |
| 8 | `first`, unsigned: number of the first of these frames |
| frames × channels × 4 | the samples, 32 bit float, frame by frame, full scale 1.0 |

- Each frame is played at its number, once. What comes too late is passed over and does not move what follows. So is what lies more than a second ahead. When a frame is sent twice in time, the later one counts.
- A frame nobody sent is silent. So is every channel nobody plays on. Nothing is ever played a second time.
- To be in time, a player keeps the card supplied for at least one `buffer`, the time until the next `POS1` and the time it takes to answer: it sends up to `next` + `buffer` + `every` + some milliseconds after each `POS1`. In the example below the 15 ms are for both of the last two.
- The rate is that of the card. It is never exactly the one it says, and the player is the one to keep step: a player with a clock of its own changes its speed a little, so that as much as it likes lies between the two.
- Several players on one channel are added up. What is over full scale is cut, and what is no number is silence.
- Where a player's sound begins and where it ends within a buffer, Audio Bridge takes up to 2 ms to come up or go down, so that nothing cracks. Nothing else is changed. When it ends just where a buffer ends, Audio Bridge cannot know in time that nothing follows, and it ends as it was sent.
- When a player leaves, chooses other channels or is gone, what it sent ahead is not played any more: within one buffer there is silence, after those 2 ms.

## One driver at a time

The first reader that opens a driver decides. Others may join it, and get `other-driver` when they ask for another one. The driver is closed when the last reader has left and the program's own window does not show it.

## An example

1. Connect, read `hello`.
2. Send `{"do":"list"}`, choose a driver.
3. Send `{"do":"open","driver":"…"}`, read `opened`.
4. Send `{"do":"listen","channels":[0,1]}`, then read `SND1` until you have enough.

To play:

1. Connect, read `hello`, look for `"plays":true`.
2. Send `{"do":"open","driver":"…","outputs":true}`, read `opened`, look for `"playable":true`.
3. Send `{"do":"play","channels":[0,1],"every":480}`, read `playing`.
4. With each `POS1` send `OUT1` from where you were, but not before `next`, up to `next` + `buffer` + 15 ms.

ASIO is a registered trademark of Steinberg Media Technologies GmbH.
