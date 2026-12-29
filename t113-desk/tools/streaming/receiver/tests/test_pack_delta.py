"""Check page moves, unaligned tails and rejection of non-receiver inputs."""
import hashlib
from pathlib import Path
import random
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import pack_delta as pack


class ReceiverPatch(unittest.TestCase):
    def test_moved_pages_and_partial_tail(self):
        p = pack.PAGE
        base = random.Random(29).randbytes(4 * p)
        target = base[2*p:3*p] + base[:p] + bytes(p) + b'new' + base[p:p+149]
        rows, compressed = pack.delta(base, target)
        self.assertEqual((rows, compressed), pack.delta(base, target))
        self.assertEqual(rows[:2], [2 * p, 0])
        self.assertEqual(rows[2], -1)
        self.assertLess(len(compressed), p)
        patch = zlib.decompress(compressed)
        self.assertEqual(len(patch), len(target))

        def decode(factory):
            return bytes(b ^ (0 if rows[i//p] < 0 else factory[rows[i//p] + i%p])
                         for i, b in enumerate(patch))

        self.assertEqual(decode(base), target)
        tampered = bytearray(base)
        tampered[31] ^= 0x80
        self.assertNotEqual(hashlib.sha256(decode(tampered)).digest(),
                            hashlib.sha256(target).digest())

    def test_reject_bad_inputs_before_writing(self):
        arm = bytes.fromhex('7f454c460101') + bytes(12) + b'\x28\0' + bytes(32)
        with tempfile.TemporaryDirectory() as work:
            out = Path(work) / 'delta.h'
            for bad in (b'', arm[:20], bytes(52), arm[:18] + b'\x3e\0' + arm[20:]):
                for args in ((arm, bad), (bad, arm)):
                    with self.assertRaises(ValueError):
                        pack.generate(out, *args)
            self.assertFalse(out.exists())


if __name__ == '__main__':
    unittest.main()
