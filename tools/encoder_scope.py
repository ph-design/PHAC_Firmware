"""Live PH-AC encoder capture. Requires the RAM target and pip package hidapi."""

import argparse
import csv
import struct
import time
from pathlib import Path

from replay_ec11 import STEP


FRAME = struct.Struct("<4sHBBII12I")
TIME_MASK = (1 << 27) - 1


class Stream:
    def __init__(self):
        self.sequence = self.tick = None
        self.us = self.lost = self.dropped = self.stalls = 0
        self.segment = -1

    def decode(self, frame):
        magic, seq, n, _, dropped, stalls, *words = FRAME.unpack(frame)
        if magic != b"PHR1" or not 1 <= n <= 12:
            raise ValueError("Not a PH-AC encoder RAM report")
        missing = 0 if self.sequence is None else (seq - self.sequence - 1) & 65535
        self.lost += missing
        self.sequence = seq
        self.dropped, self.stalls = dropped, stalls
        for i, word in enumerate(words[:n]):
            tick = word >> 5
            if self.tick is None or (i == 0 and missing) or word & 16:
                self.segment += 1
            if self.tick is not None:
                self.us += (tick - self.tick) & TIME_MASK
            self.tick = tick
            yield self.us, (word >> 2) & 3, word & 3, self.segment


class Axis:
    def __init__(self):
        self.level = self.last_edge = self.segment = None
        self.direction = self.pos = self.neg = self.invalid = self.returns = 0

    def update(self, us, state, segment):
        if segment != self.segment:
            self.segment, self.level, self.direction = segment, state, 0
        if state == self.level:
            return
        step = STEP[self.level][state]
        self.pos += step > 0
        self.neg += step < 0
        self.invalid += step == 0
        if step and step == -self.direction and us - self.last_edge <= 2000:
            self.returns += 1
        self.level, self.last_edge, self.direction = state, us, step

    def __str__(self):
        return (f"BA={self.level:02b} +{self.pos}/-{self.neg} net={self.pos-self.neg:+d}"
                f" two_bit={self.invalid} back<=2ms={self.returns}")


def capture(device, args):
    stream = Stream()
    x, y = Axis(), Axis()
    first = bytes(device.read(64, 2000))
    if len(first) != 64 or first[:4] != b"PHR1":
        raise RuntimeError("No PHR1 stream. Load PHAC-Encoder-RAM first.")
    if args.reboot:
        if device.write(b"\x00PHR1EXIT" + bytes(56)) != 65:
            raise RuntimeError("Reboot command failed")
        print("Requested reboot to the original Flash firmware.")
        return
    start = next_status = time.monotonic()
    with args.output.open("x", newline="") as dest:
        writer = csv.writer(dest)
        writer.writerow(("t_us", "x", "y", "segment"))
        frame = first
        while True:
            if len(frame) != FRAME.size:
                raise RuntimeError("Incomplete report or device disconnected")
            for row in stream.decode(frame):
                writer.writerow(row)
                us, a, b, seg = row
                x.update(us, a, seg)
                y.update(us, b, seg)
            now = time.monotonic()
            done = (now - start >= args.seconds or
                    (args.stop_file and args.stop_file.exists()))
            if now >= next_status or done:
                dest.flush()
                print(f"{stream.us/1e6:7.3f}s X {x} | Y {y} | "
                      f"lost={stream.lost} dropped={stream.dropped} "
                      f"stalls={stream.stalls} segments={stream.segment+1}", flush=True)
                next_status = now + 1
            if done:
                return
            frame = bytes(device.read(64, 1000))


def open_device():
    import hid
    paths = [d["path"] for d in hid.enumerate(0x5048, 0x4010)
             if d["interface_number"] == 3 and d["usage_page"] == 0xff00]
    if len(paths) != 1:
        raise RuntimeError(f"Expected one PH-AC Raw HID interface, found {len(paths)}")
    device = hid.device()
    device.open_path(paths[0])
    return device


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, nargs="?", help="new CSV file")
    parser.add_argument("--seconds", type=float, default=60)
    parser.add_argument("--stop-file", type=Path, help="finish when this path exists")
    parser.add_argument("--reboot", action="store_true", help="exit RAM after verifying PHR1")
    args = parser.parse_args()
    if not args.reboot and not args.output:
        parser.error("supply the output path or --reboot")
    device = open_device()
    try:
        capture(device, args)
    finally:
        device.close()


if __name__ == "__main__":
    main()
