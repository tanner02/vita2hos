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


def record(width=2, height=2, pitch=64, gamma=0, magic=b"V2GXC001"):
    payload = bytes(range(pitch * height))
    header = struct.pack("<8sQ8I", magic, 0x123456789abc, 7,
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

    def test_after_color_preserves_raw_bytes_and_rejects_phase_crossing(self):
        raw = record(magic=b"V2GXA001")
        metadata, payload = d.decode_after_color(raw, STATE)
        self.assertEqual(payload, bytes(range(128)))
        self.assertEqual(metadata["phase"], "after")
        self.assertIn("after all primitives", metadata["scope"])
        self.assertIn("postidle", metadata["scope"])
        self.assertIn("decoder does not prove ordering or GPU completion", metadata["scope"])
        with self.assertRaises(ValueError):
            d.decode_color(raw, STATE)
        with self.assertRaises(ValueError):
            d.decode_after_color(record(), STATE)

    def test_after_color_strict_validation(self):
        raw = record(magic=b"V2GXA001")
        malformed = [raw[:47], raw[:-1], raw + b"x", b"badmagic" + raw[8:]]
        for offset, value in [(16, 128), (20, 0), (24, 4097), (28, 63), (32, 2),
                              (36, 2), (40, len(raw)), (44, 1)]:
            bad = bytearray(raw)
            struct.pack_into("<I", bad, offset, value)
            malformed.append(bad)
        bad = bytearray(raw[:48])
        struct.pack_into("<8I", bad, 16, 7, 4096, 4096, 65536, 1, 0, 65536 * 4096, 0)
        malformed.append(bad)
        for bad in malformed:
            with self.subTest(size=len(bad)), self.assertRaises(ValueError):
                d.decode_after_color(bad, STATE)
        for state in (dict(STATE, epoch="0000000000000001"), dict(STATE, index=8),
                      dict(STATE, width=3), dict(STATE, height=3)):
            with self.subTest(state=state), self.assertRaises(ValueError):
                d.decode_after_color(raw, state)
        with self.assertRaises(ValueError):
            d.decode_after_color(record(17, 2, 64, magic=b"V2GXA001"), dict(STATE, width=17))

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

    def test_cli_writes_valid_pair_raw_and_metadata(self):
        draw = state_fixture.record()
        state, _, _ = d.decode(draw)
        before = struct.pack("<8sQ8I", b"V2GXC001", int(state["epoch"], 16), state["index"],
                             state["width"], state["height"], 256, 1, 0, 256 * state["height"], 0)
        after = struct.pack("<8sQ8I", b"V2GXA001", int(state["epoch"], 16), state["index"],
                            state["width"], state["height"], 256, 1, 0, 256 * state["height"], 0)
        before_pixels, after_pixels = bytes(range(256)) * state["height"], bytes(reversed(range(256))) * state["height"]
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            draw_path, before_path, after_path, output = (root / "sample.draw", root / "before.color",
                                                          root / "after.color", root / "decoded")
            draw_path.write_bytes(draw)
            before_path.write_bytes(before + before_pixels)
            after_path.write_bytes(after + after_pixels)
            result = subprocess.run([sys.executable, str(DECODER), str(draw_path), "--output", str(output),
                                     "--color", str(before_path), "--after-color", str(after_path)],
                                    capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual((output / "color.bin").read_bytes(), before_pixels)
            self.assertEqual((output / "after-color.bin").read_bytes(), after_pixels)
            metadata = json.loads((output / "state.json").read_text())
            self.assertEqual(metadata["after_color"]["phase"], "after")
            self.assertIn("after all primitives", metadata["after_color"]["scope"])

    def test_cli_requires_before_and_rejects_mismatched_pair_before_output(self):
        draw = state_fixture.record()
        state, _, _ = d.decode(draw)
        def sidecar(magic, width, pitch=256, gamma=0):
            pixels = bytes(pitch * state["height"])
            return struct.pack("<8sQ8I", magic, int(state["epoch"], 16), state["index"], width,
                               state["height"], pitch, 1, gamma, len(pixels), 0) + pixels
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            draw_path, before_path, after_path = root / "sample.draw", root / "before.color", root / "after.color"
            draw_path.write_bytes(draw)
            before_path.write_bytes(sidecar(b"V2GXC001", state["width"]))
            after_path.write_bytes(sidecar(b"V2GXA001", state["width"]))
            output = root / "without-before"
            result = subprocess.run([sys.executable, str(DECODER), str(draw_path), "--output", str(output),
                                     "--after-color", str(after_path)], capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertFalse(output.exists())
            for wrong in (sidecar(b"V2GXA001", state["width"] + 1),
                          sidecar(b"V2GXA001", state["width"], pitch=320),
                          sidecar(b"V2GXA001", state["width"], gamma=1)):
                after_path.write_bytes(wrong)
                output = root / "invalid-pair"
                result = subprocess.run([sys.executable, str(DECODER), str(draw_path), "--output", str(output),
                                         "--color", str(before_path), "--after-color", str(after_path)],
                                        capture_output=True, text=True)
                self.assertNotEqual(result.returncode, 0)
                self.assertFalse(output.exists())


if __name__ == "__main__":
    unittest.main()
