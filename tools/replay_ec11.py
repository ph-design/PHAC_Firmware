"""Replay t_us,x,y,segment CSV through the PHAC ec11.c event queues.

Each valid GPIO transition is passed directly to ec11_update at its timestamp.
This models callback counts before Y inversion. It skips PIO sampling, main
loop timing, IRQ jitter, timer wrap and USB. Each segment starts at its first
state and finishes with the knobs at rest long enough to drain both queues.
"""

import argparse
import csv
from collections import deque


# ec11.pio: row = previous BA, column = new BA (A is bit 0).
STEP = ((0, -1, 1, 0), (1, 0, 0, -1), (-1, 0, 0, 1), (0, 1, -1, 0))
PERIOD_US = 1000


def eased_delay(i):
    t = i / 12
    return int(12000 * t**3 * (t * (t * 6 - 15) + 10))


# Queue size and delays from modules/encoder/ec11.c, ddea1c3 and 722da47.
MODELS = {
    "1.0.0": (32, (1000,) * 6),
    "1.1.0": (64, tuple(eased_delay(i) for i in range(1, 13))),
}


class Queue:
    def __init__(self, version, phase):
        self.capacity, self.delays = MODELS[version]
        self.phase = phase
        self.pending = deque()
        self.positive = self.negative = self.cleared = self.full = 0
        self.direction = self.next_tick = 0

    def end_segment(self):
        self.dispatch()
        self.direction = self.next_tick = 0

    def dispatch(self, before=None):
        # Jump over idle ticks. FIFO order matters when delay ramps overlap.
        while self.pending:
            due = self.pending[0]
            tick = max(self.next_tick, due + (self.phase - due) % PERIOD_US)
            if before is not None and tick >= before:  # input wins ties
                return
            self.pending.popleft()
            self.next_tick = tick + PERIOD_US
            if self.direction > 0:
                self.positive += 1
            else:
                self.negative += 1

    def edge(self, t, direction):
        self.dispatch(before=t)
        if direction != self.direction:
            self.cleared += len(self.pending)
            self.pending.clear()
            self.direction = direction
        accepted = min(self.capacity - len(self.pending), len(self.delays))
        self.full += len(self.delays) - accepted
        self.pending.extend(t + delay for delay in self.delays[:accepted])


def read_csv(file):
    rows = csv.reader(file)
    if next(rows, None) != ["t_us", "x", "y", "segment"]:
        raise ValueError("expected CSV header t_us,x,y,segment")
    for row in rows:
        try:
            t, x, y, segment = row
            t, x, y = int(t), int(x), int(y)
            if t < 0 or x not in range(4) or y not in range(4) or not segment:
                raise ValueError
        except ValueError:
            raise ValueError(f"invalid sample at line {rows.line_num}") from None
        yield t, x, y, segment


def replay(rows, versions, phases):
    axes = [{(v, p): Queue(v, p) for v in versions for p in phases} for _ in "XY"]
    # Per axis: positive steps, negative steps, simultaneous two-bit changes.
    raw = [[0, 0, 0], [0, 0, 0]]
    segments = 0
    previous = last_segment = last_t = None
    for t, x, y, segment in rows:
        if previous is None or segment != last_segment:
            if previous is not None:
                for axis in axes:
                    for queue in axis.values():
                        queue.end_segment()
            segments += 1
        else:
            if t < last_t:
                raise ValueError(f"time decreased within segment {segment} at {t} us")
            for i, state in enumerate((x, y)):
                old = previous[i]
                if old == state:
                    continue
                direction = STEP[old][state]
                if direction == 0:
                    raw[i][2] += 1
                    continue
                raw[i][0 if direction > 0 else 1] += 1
                for queue in axes[i].values():
                    queue.edge(t, direction)
        previous, last_t, last_segment = (x, y), t, segment
    if not segments:
        raise ValueError("no samples")
    for axis in axes:
        for queue in axis.values():
            queue.end_segment()
    return segments, raw, axes


def report(segments, raw, axes):
    print(f"{segments} independent segment(s), queues drained at each end. "
          "Ideal GPIO -> ec11_update, before Y inversion, no PIO or USB.")
    for name, (pos, neg, invalid), axis in zip("XY", raw, axes):
        print(f"{name} raw +{pos}/-{neg} net={pos-neg:+d} two_bit={invalid}")
        print("version  phase_us   cb+   cb-     net   ideal   error   cleared    full")
        for (version, phase), q in axis.items():
            net = q.positive - q.negative
            ideal = (pos - neg) * len(q.delays)
            print(f"{version:7} {phase:9} {q.positive:5} {q.negative:5} "
                  f"{net:+7} {ideal:+7} {net-ideal:+7} {q.cleared:9} {q.full:7}")


def self_test():
    # Expected counts checked against both C revisions with a mock 1 ms timer.
    rows = [(0, 0, 0, 0), (100, 2, 1, 0), (2100, 0, 0, 0)]
    _, raw, (x, y) = replay(rows, MODELS, [0])
    assert raw == [[1, 1, 0], [1, 1, 0]]
    for version, expected in (("1.0.0", (1, 6, 5)), ("1.1.0", (2, 12, 10))):
        a, b = x[version, 0], y[version, 0]
        assert (a.positive, a.negative, a.cleared) == expected
        assert (b.positive, b.negative) == (a.negative, a.positive)
    for dt, expected in [(12500, (480, 480, 960, 960)), (5000, (426, 426, 457, 456))]:
        rows = [(0, 0, 0, 0)] + [(100 + dt*i, (2, 3, 1, 0)[i % 4], 0, 0) for i in range(80)]
        _, _, (x, _) = replay(rows, MODELS, [0, 250])
        assert tuple(q.positive for q in x.values()) == expected
        assert all(q.positive + q.full == 80 * len(q.delays) for q in x.values())
    rows = [(0, 0, 0, 0), (1, 3, 0, 0), (2, 1, 2, 1)]
    segments, raw, _ = replay(rows, MODELS, [0])
    assert segments == 2 and raw == [[0, 0, 1], [0, 0, 0]]
    print("PASS: 1.0.0 and 1.1.0 reversal, saturation, phases, two-bit jump and segment reset")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv", nargs="?")
    parser.add_argument("--version", choices=MODELS, help="default: replay both versions")
    parser.add_argument("--phase-us", type=int, nargs="+", default=[0, 250, 500, 750],
                        help="timer phase(s) relative to t_us=0, in [0, 999]")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        self_test()
        if not args.csv:
            return
    if not args.csv or any(p not in range(PERIOD_US) for p in args.phase_us):
        parser.error("expected a CSV file and phases between 0 and 999 us")
    try:
        with open(args.csv, encoding="utf-8-sig", newline="") as file:
            report(*replay(read_csv(file), [args.version] if args.version else MODELS, args.phase_us))
    except (OSError, ValueError, csv.Error) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
