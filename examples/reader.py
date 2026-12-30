# SPDX-License-Identifier: CC0-1.0

r"""A small reader, with nothing but Python's own library.

    python reader.py NAME                  shows the drivers
    python reader.py NAME "driver name"    shows the levels of the first two inputs

NAME is the first part of the pipe's name: \\.\pipe\NAME-1
"""

import array
import json
import math
import struct
import sys

SOUND_HEAD = struct.Struct("<IIIIQq")  # stream, frames, channels, set, first, time


def read_all(pipe, count):
    data = bytearray()
    while len(data) < count:
        part = pipe.read(count - len(data))
        if not part:
            raise EOFError("the connection has ended")
        data += part
    return bytes(data)


def read_message(pipe):
    kind, length = struct.unpack("<4sI", read_all(pipe, 8))
    if length > 16 * 1024 * 1024:
        raise ValueError("this is not the format")
    return kind, read_all(pipe, length)


def send(pipe, command):
    text = json.dumps(command).encode("utf-8")
    pipe.write(b"TEXT" + struct.pack("<I", len(text)) + text)


def decibels(peak):
    return f"{20 * math.log10(peak):7.1f} dBFS" if peak > 0 else "   -inf dBFS"


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    try:
        pipe = open(rf"\\.\pipe\{sys.argv[1]}-1", "r+b", buffering=0)
    except OSError as problem:
        print("The program does not run, or is not open to this user:", problem)
        return 1

    with pipe:
        if len(sys.argv) < 3:
            send(pipe, {"do": "list"})
        else:
            send(pipe, {"do": "open", "driver": sys.argv[2]})

        rate = 48000
        following = None  # the number of the frame that comes next, when nothing is missing
        frames_seen = 0
        peaks = [0.0, 0.0]
        while True:
            kind, body = read_message(pipe)
            if kind == b"TEXT":
                message = json.loads(body)
                print(message)
                what = message.get("is")
                if what in ("list", "error"):
                    return 0 if what == "list" else 1
                if what == "opened":
                    rate = message["rate"]
                    following = None
                    first_two = list(range(min(2, len(message["channels"]))))
                    # The choice stays when the driver is opened again, so this could be left out then.
                    send(pipe, {"do": "listen", "channels": first_two})
            elif kind == b"SND1":
                stream, frames, channels, choice, first, time = SOUND_HEAD.unpack_from(body)
                if following is not None and first > following:
                    print(first - following, "frames are missing")
                following = first + frames
                samples = array.array("f", body[SOUND_HEAD.size :])
                for channel in range(min(channels, 2)):
                    loudest = max((abs(s) for s in samples[channel::channels]), default=0.0)
                    peaks[channel] = max(peaks[channel], loudest)
                frames_seen += frames
                if frames_seen >= rate:
                    print("  ".join(decibels(peak) for peak in peaks), flush=True)
                    frames_seen = 0
                    peaks = [0.0, 0.0]
            # A kind that is not known is passed over.


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (EOFError, KeyboardInterrupt) as end:
        print(end or "ended")
