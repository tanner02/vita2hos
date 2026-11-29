import importlib.util
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

spec = importlib.util.spec_from_file_location("decoder", Path(__file__).parents[2] / "tools/decode-shader-input.py")
decoder = importlib.util.module_from_spec(spec)
spec.loader.exec_module(decoder)


def identity(size=156, count=2, name=b"vert"):
    gxp = bytearray(size)
    gxp[:4] = b"GXP\0"
    struct.pack_into("<I", gxp, 8, size)
    attrs = struct.pack("<II", 1 | 4 << 16, 1 | 4 << 8 | 3 << 16) * count
    return b"V2GXPK01:" + (struct.pack("<III", size, count, len(name)) + name + gxp + attrs).hex().encode()


class DecodeTests(unittest.TestCase):
    def test_lossless_fields(self):
        gxp, metadata = decoder.decode(identity())
        self.assertEqual(len(gxp), 156)
        self.assertEqual(metadata["name"], "vert")
        self.assertEqual(metadata["attributes"][0], {"stream_index": 1, "offset": 4, "format": 1,
                         "components": 4, "register_index": 3, "packed_words": [262145, 197633]})

    def test_bounds_and_carrier_rejections(self):
        raw = identity()
        malformed = [b"", raw[:32], raw[:-1], raw + b"00", raw + b"\n", raw.replace(b"00", b"GG", 1),
                     raw.replace(b"9c", b"9C", 1), b"V2GXPK00:" + raw[9:]]
        for size, count, name_size in [(155, 2, 4), (524289, 2, 4), (156, 17, 4), (156, 2, 0), (156, 2, 65)]:
            malformed.append(raw[:9] + struct.pack("<III", size, count, name_size).hex().encode() + raw[33:])
        for bad in malformed:
            with self.subTest(bad=bad[:40]), self.assertRaises(ValueError):
                decoder.decode(bad)

    def test_inner_gxp_consistency(self):
        raw = identity()
        start = 33 + 8
        for offset, value in [(start, b"00"), (start + 16, b"ff")]:
            with self.assertRaises(ValueError):
                decoder.decode(raw[:offset] + value + raw[offset + 2:])

    def test_maximum_valid_capture(self):
        gxp, metadata = decoder.decode(identity(524288, 16, b"n" * 64))
        self.assertEqual(len(gxp), 524288)
        self.assertEqual(len(metadata["attributes"]), 16)

    def test_cli_preserves_existing_output(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source, output = root / "sample.identity", root / "decoded"
            source.write_bytes(identity())
            command = [sys.executable, str(Path(decoder.__file__)), str(source), "--output", str(output)]
            self.assertEqual(subprocess.run(command, capture_output=True).returncode, 0)
            before = (output / "shader.gxp").read_bytes()
            self.assertEqual((output / "attributes.tsv").read_text(), "1\t4\t1\t4\t3\n" * 2)
            self.assertNotEqual(subprocess.run(command, capture_output=True).returncode, 0)
            self.assertEqual((output / "shader.gxp").read_bytes(), before)
            source.write_bytes(identity() + b"\n")
            command[-1] = str(root / "invalid")
            self.assertNotEqual(subprocess.run(command, capture_output=True).returncode, 0)
            self.assertFalse((root / "invalid").exists())


if __name__ == "__main__":
    unittest.main()
