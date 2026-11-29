import hashlib
import importlib.util
from pathlib import Path
import struct
import sys
import unittest

spec = importlib.util.spec_from_file_location("decoder", Path(__file__).parents[2] / "tools/decode-draw-state.py")
d = importlib.util.module_from_spec(spec)
spec.loader.exec_module(d)


def record(full=16):
    metadata = bytearray(2600)
    struct.pack_into("<I", metadata, 0, 0x1234)
    metadata[16:56] = hashlib.sha1(b"abc").hexdigest().encode()
    struct.pack_into("<II", metadata, 324, 64, 32)
    struct.pack_into("<I", metadata, 2352, full)
    struct.pack_into("<I", metadata, 2472, full)
    struct.pack_into("<I", metadata, 2476, 16)
    struct.pack_into("<I", metadata, 2596, 16)
    prefix = min(full, 65536)
    return struct.pack("<8sQ11I", b"V2GXD001", 0x123456789abc, 0, 2600,
                       full, 16, prefix, 16, 4, 0, 6, 1, 0x42) + metadata + b"1" * prefix + b"r" * 16


class DecodeTests(unittest.TestCase):
    def test_fields_and_prefixes(self):
        meta, vertex, fragment = d.decode(record())
        self.assertEqual((meta["context"], meta["width"], meta["height"]), (0x1234, 64, 32))
        self.assertEqual(meta["vertex_identity"], hashlib.sha1(b"abc").hexdigest())
        self.assertEqual(meta["call"]["dirty_before_flush"], 0x42)
        self.assertEqual((vertex, fragment), (b"1" * 16, b"r" * 16))

    def test_full_buffer_can_exceed_saved_prefix(self):
        meta, vertex, _ = d.decode(record(70000))
        self.assertEqual(len(vertex), 65536)
        self.assertTrue(meta["vertex_uniforms"]["truncated"])

    def test_malformed_records(self):
        raw = record()
        malformed = [b"", raw[:59], raw[:-1], raw + b"x", b"badmagic" + raw[8:], b"x" * (d.MAX_SIZE + 1)]
        for offset, value in [(16, 128), (20, 2599), (32, 17), (24, 15),
                              (60 + 276, 33), (60 + 2152, 17), (60 + 2284, 5),
                              (60 + 2472, 32), (60 + 2352, 17)]:
            bad = bytearray(raw)
            struct.pack_into("<I", bad, offset, value)
            malformed.append(bad)
        bad = bytearray(raw)
        bad[76] = ord("G")
        malformed.append(bad)
        for bad in malformed:
            with self.subTest(size=len(bad)), self.assertRaises(ValueError):
                d.decode(bad)


if __name__ == "__main__":
    if len(sys.argv) == 3:
        host, arm = map(Path, sys.argv[1:])
        assert host.read_bytes() == arm.read_bytes() == record(), "Native C encoders disagree with independent Python fixture"
        sys.argv = sys.argv[:1]
    unittest.main()
