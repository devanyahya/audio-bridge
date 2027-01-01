# SPDX-License-Identifier: CC0-1.0

r"""A small player, with nothing but Python's own library.

    python player.py NAME "driver name"    plays a quiet tone on the first two outputs for five seconds

NAME is the first part of the pipe's name: \\.\pipe\NAME-1
"""

import array
import json
import math
import struct
import sys

POSITION = struct.Struct("<IIQq")  # stream, buffer, next, time
PLAY_HEAD = struct.Struct("<IIIIQ")  # stream, frames, channels, set, first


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


def send(pipe, kind, body):
    pipe.write(kind + struct.pack("<I", len(body)) + body)


def send_command(pipe, command):
    send(pipe, b"TEXT", json.dumps(command).encode("utf-8"))


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    try:
        pipe = open(rf"\\.\pipe\{sys.argv[1]}-1", "r+b", buffering=0)
    except OSError as problem:
        print("The program does not run, or is not open to this user:", problem)
        return 1

    with pipe:
        send_command(pipe, {"do": "open", "driver": sys.argv[2], "outputs": True})
        rate = 48000
        every = 480
        choice = 0
        stream = None
        sent = 0  # the number after the last frame that was sent
        seconds = 0.0
        while seconds < 5:
            kind, body = read_message(pipe)
            if kind == b"TEXT":
                message = json.loads(body)
                print(message)
                what = message.get("is")
                if what == "error":
                    return 1
                # Without `playable` an error follows that says why.
                if what == "opened" and message.get("playable"):
                    rate = message["rate"]
                    every = int(rate / 100)
                    # The choice stays when the driver is opened again, so this could be left out then.
                    send_command(pipe, {"do": "play", "channels": [0, 1], "every": every})
                if what == "playing":
                    choice = message["set"]
            elif kind == b"POS1":
                now_stream, buffer, following, time = POSITION.unpack_from(body)
                if now_stream != stream:
                    stream = now_stream  # the numbers begin anew
                    sent = following
                if following > sent:
                    print(following - sent, "frames came too late")
                    sent = following
                # For the next buffer, until the next position comes, and for the way there.
                until = following + buffer + every + int(rate * 0.015)
                if until <= sent:
                    continue
                samples = array.array("f")
                for number in range(sent, until):
                    sample = 0.1 * math.sin(2 * math.pi * 440 * number / rate)
                    samples.extend((sample, sample))
                head = PLAY_HEAD.pack(stream, until - sent, 2, choice, sent)
                send(pipe, b"OUT1", head + samples.tobytes())
                seconds += (until - sent) / rate
                sent = until
            # A kind that is not known is passed over.
    # What was sent ahead is not played any more: the tone goes down at once, without a crack.
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (EOFError, KeyboardInterrupt) as end:
        print(end or "ended")
