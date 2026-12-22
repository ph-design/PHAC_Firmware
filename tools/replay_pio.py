"""Offline PHAC 1.0.0 PIO and queue sensitivity to sample phase.

Each burst is bracketed by a steady state. The last state persists through
the next sample and callbacks drain at rest. For selected subwindows this
is a hypothetical isolated replay. No physical direction or turn count is
assumed. A is bit zero. Callback counts are prior to the Y sign inversion.
"""
import argparse
import itertools
import re
import statistics
from pathlib import Path

from replay_ec11 import STEP, Queue, read_csv


def cycles():
    root = Path(__file__).resolve().parents[1]
    # IN at PC 18, MOV OSR, MOV PC, then jump table at prev*4+curr.
    # All conditional JMP Y-- have the following instruction as target.
    source = (root / "generated" / "ec11.pio.h").read_text()
    code = [int(v, 16) for v in re.findall(r"^\s*(0x[0-9a-f]+),\s*//", source, re.M)]
    assert len(code) == 24 and code[18] == 0x4002 and code[16] == 0x8000
    result = []
    for pc in range(16):
        n = 3
        while pc != 18:
            instruction = code[pc]
            if instruction < 8192:
                pc = instruction & 31
            else:
                pc = 15 if pc == 23 else pc + 1
            n += 1
            assert n <= 10
        result.append(n)
    assert result == [7, 8, 10, 7, 10, 7, 7, 8, 8, 7, 7, 10, 7, 10, 7, 6]
    return result


CYCLES = cycles()
# clk_sys=125 MHz, 125e6/30 rounded to f32 then truncated to 16.8 bits.
# Units: 0.01 us. The fractional divider is represented by its average.
TICK = 30319


def bursts(rows, axis, gap=150000):
    group = []
    for a, b in zip(rows, rows[1:]):
        if a[-1] != b[-1]:
            if group:
                yield group
            group = []
            continue
        if a[axis] == b[axis]:
            continue
        if group and b[0] - group[-1][0] >= gap:
            yield group
            group = []
        group.append((b[0], a[axis], b[axis]))
    if group:
        yield group


def sampled(events, i, phases):
    prev = events[0][1]
    first_period = CYCLES[5 * prev] * TICK
    t = events[0][0] * 100 + first_period * i // phases
    j = 0
    while j < len(events):
        while j < len(events) and events[j][0] * 100 <= t:
            j += 1
        state = events[j-1][2]
        n = CYCLES[prev * 4 + state]
        if prev != state:
            # The PUSH occurs two instructions before the next IN.
            yield (t + (n-2) * TICK) // 100, prev, state
        prev = state
        t += n * TICK


def count(events):
    signs = [STEP[a][b] for _, a, b in events]
    return signs.count(1), signs.count(-1), sum(signs), signs.count(0)


def callback_counts(events, phase):
    # Upper-level sensitivity only: assumes CPU consumes every PIO push,
    # ignoring blocking FIFO reads, other axis, USB and interrupt jitter.
    q = Queue("1.0.0", phase)
    for t, a, b in events:
        d = STEP[a][b]
        if d:
            q.edge(t, d)
    q.end_segment()
    return q.positive, q.negative, q.positive-q.negative, q.cleared, q.full


def summary(data):
    return " ".join(f"{min(col)}/{statistics.median(col):g}/{max(col)}" for col in zip(*data))


def report(label, events, phases):
    brief = [(b[0]-a[0], a[1] == b[2]) for a, b in zip(events, events[1:])]
    runs = [(pin, list(g)) for pin, g in itertools.groupby(events, key=lambda r:r[1]^r[2])]
    pin, longest = max(runs, key=lambda s:len(s[1]))
    print(f"{label} {events[0][0]/1e6:.6f}..{events[-1][0]/1e6:.6f} s, "
          f"changes={len(events)} raw(+ - net two_bit)={count(events)} "
          f"immediate_returns(<100us)={sum(d < 100 and back for d,back in brief)} "
          f"longest_run(mask,count,us)={pin},{len(longest)},{longest[-1][0]-longest[0][0]}")
    pio, cb = [], []
    for i in range(phases):
        snap = list(sampled(events, i, phases))
        pio.append(count(snap))
        cb.extend(callback_counts(snap,p) for p in (0,250,500,750))
    print("  PIO (+ - net two_bit)", summary(pio))
    print("  callbacks (+ - net clear full)", summary(cb),
          f"nonzero_net={sum(r[2] != 0 for r in cb)}/{len(cb)}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv")
    parser.add_argument("--phases", type=int, default=512)
    parser.add_argument("--window", nargs=2, type=float, metavar=("START_SEC","END_SEC"))
    args = parser.parse_args()
    if args.phases < 1:
        parser.error("need at least one PIO phase")
    with open(args.csv, encoding="utf-8-sig", newline="") as f:
        rows = list(read_csv(f))
    print(f"{args.phases} PIO phases x 4 timer phases. Each column min/median/max.")
    for axis in (1,2):
        for i, group in enumerate(bursts(rows,axis)):
            if args.window:
                lo, hi = args.window
                group = [e for e in group if lo <= e[0]/1e6 < hi]
            if group:
                report("XY"[axis-1]+str(i),group,args.phases)


if __name__ == "__main__":
    main()
