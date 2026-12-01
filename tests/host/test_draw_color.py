import importlib.util
import json
from pathlib import Path
import subprocess
import struct
import sys
import tempfile
import unittest
import test_draw_state_decode as state_fixture

spec = importlib.util.spec_from_file_location("decoder", Path(__file__).parents[2] / "tools/decode-draw-state.py")
d = importlib.util.module_from_spec(spec)
spec.loader.exec_module(d)


def record(width=2, height=2, pitch=64, gamma=0):
    payload = bytes(range(pitch * height))
    header = struct.pack("<8sQ8I", b"V2GXC001", 0x123456789abc, 7,
                         width, height, pitch, 1, gamma, len(payload), 0)
    return header + payload


STATE = {"epoch": "0000123456789abc", "index": 7, "width": 2, "height": 2}
DECODER = Path(__file__).parents[2] / "tools/decode-draw-state.py"


class ColorDecodeTests(unittest.TestCase):
    def test_raw_pixels_and_padding_are_preserved(self):
        metadata, payload = d.decode_color(record(), STATE)
        self.assertEqual(len(payload), 128)
        self.assertEqual(payload, bytes(range(128)))
        self.assertEqual((metadata["width"], metadata["height"], metadata["pitch"]), (2, 2, 64))
        self.assertEqual(metadata["format"], "raw-rgba8")
        self.assertEqual(metadata["gamma"], 0)

    def test_padded_single_pixel_and_gamma_attachment_mode(self):
        metadata, payload = d.decode_color(record(1, 1, 64, 1), dict(STATE, width=1, height=1))
        self.assertEqual(len(payload), 64)
        self.assertEqual(metadata["gamma"], 1)
        self.assertEqual(metadata["gamma_scope"], "render-attachment")

    def test_rejects_malformed_headers_correlation_and_extents(self):
        raw = record()
        malformed = [b"", raw[:47], raw[:-1], raw + b"x", b"badmagic" + raw[8:]]
        for offset, value in [(16, 128), (20, 0), (24, 4097), (28, 63), (32, 2),
                              (36, 2), (40, len(raw)), (44, 1)]:
            bad = bytearray(raw)
            struct.pack_into("<I", bad, offset, value)
            malformed.append(bad)
        # A claimed oversized span is rejected before payload access/allocation.
        bad = bytearray(raw[:48])
        struct.pack_into("<8I", bad, 16, 7, 4096, 4096, 65536, 1, 0, 65536 * 4096, 0)
        malformed.append(bad)
        for bad in malformed:
            with self.subTest(size=len(bad)), self.assertRaises(ValueError):
                d.decode_color(bad, STATE)
        for state in (dict(STATE, epoch="0000000000000001"), dict(STATE, index=8),
                      dict(STATE, width=3), dict(STATE, height=3)):
            with self.subTest(state=state), self.assertRaises(ValueError):
                d.decode_color(raw, state)

    def test_pitch_must_fit_width(self):
        state = dict(STATE, width=17, height=2)
        with self.assertRaises(ValueError):
            d.decode_color(record(17, 2, 64), state)

    def test_cli_writes_color_and_metadata_without_overwriting(self):
        draw = state_fixture.record()
        state, _, _ = d.decode(draw)
        sidecar = struct.pack("<8sQ8I", b"V2GXC001", int(state["epoch"], 16), state["index"],
                              state["width"], state["height"], 256, 1, 1, 256 * state["height"], 0)
        pixels = bytes(256 * state["height"])
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            draw_path, color_path = root / "sample.draw", root / "sample.color"
            draw_path.write_bytes(draw)
            color_path.write_bytes(sidecar + pixels)
            output = root / "decoded"
            result = subprocess.run([sys.executable, str(DECODER), str(draw_path), "--output", str(output),
                                     "--color", str(color_path)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual((output / "color.bin").read_bytes(), pixels)
            metadata = json.loads((output / "state.json").read_text())
            self.assertEqual(metadata["color"]["gamma"], 1)
            self.assertIn("queued before draw color", metadata["color"]["scope"])

            marker = output / "keep.txt"
            marker.write_text("existing")
            result = subprocess.run([sys.executable, str(DECODER), str(draw_path), "--output", str(output),
                                     "--color", str(color_path)], capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(marker.read_text(), "existing")

    def test_bad_color_cli_does_not_create_output(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            draw_path, color_path, output = root / "sample.draw", root / "bad.color", root / "decoded"
            draw_path.write_bytes(state_fixture.record())
            color_path.write_bytes(b"not a color sidecar")
            result = subprocess.run([sys.executable, str(DECODER), str(draw_path), "--output", str(output),
                                     "--color", str(color_path)], capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertFalse(output.exists())


if __name__ == "__main__":
    unittest.main()
