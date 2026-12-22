"""Offline tests. Run with python -B tools/test_encoder_scope.py."""

import unittest

from encoder_scope import FRAME, TIME_MASK, Stream
from encoder_web import Session
from replay_ec11 import self_test
from replay_pio import sampled, count


def packet(seq, *samples):
    return FRAME.pack(b"PHR1", seq, len(samples), 0, 0, 0, *samples, *([0]*(12-len(samples))))


class TestScope(unittest.TestCase):
    def test_wrap_and_gaps(self):
        stream = Stream()
        rows = list(stream.decode(packet(65535, TIME_MASK << 5 | 6)))
        rows.extend(stream.decode(packet(0, 3, 32 | 10)))
        self.assertEqual(rows, [(0, 1, 2, 0), (1, 0, 3, 0), (2, 2, 2, 0)])
        self.assertEqual(stream.lost, 0)
        rows = list(stream.decode(packet(3, 64, 96 | 16 | 15)))
        self.assertEqual(rows, [(3, 0, 0, 1), (4, 3, 3, 2)])
        self.assertEqual(stream.lost, 2)
        with self.assertRaises(ValueError):
            list(stream.decode(bytes(64)))

    def test_session(self):
        session = Session()
        for row in [(0, 0, 0, 0), (1, 0, 0, 0), (30, 2, 3, 0),
                    (130, 0, 3, 0), (140, 1, 0, 1), (180, 1, 0, 1)]:
            session.add(row)
        status = session.status()
        self.assertEqual((status["total"], status["us"]), (4, 180))
        x, y = session.axes
        self.assertEqual((x.pos, x.neg, x.returns), (1, 1, 1))
        self.assertEqual((y.pos, y.neg, y.invalid), (0, 0, 1))

    def test_pio(self):
        edges = [(0, 0, 2), (12500, 2, 3), (25000, 3, 1), (37500, 1, 0)]
        for i in range(32):
            self.assertEqual(count(sampled(edges, i, 32)), (4, 0, 4, 0))

    def test_queue(self):
        self_test()


if __name__ == "__main__":
    unittest.main()
