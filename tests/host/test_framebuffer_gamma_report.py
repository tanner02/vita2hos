import importlib.util
from pathlib import Path
import struct
import unittest


ROOT = Path(__file__).resolve().parents[2]
path = ROOT / "tests/hardware/surface_probe/verify-framebuffer-gamma.py"
spec = importlib.util.spec_from_file_location("framebuffer_gamma_report", path)
gamma = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gamma)


def word(label, value):
    return f"{label} 0x{value:08x}"


def make_report(actual_adjust=None, expected_adjust=None, alpha_bad=False,
                outside_bad=False, summary_override=None, scope=True,
                fail=False, truncate=False):
    base = gamma._BASE
    lines = ["draw_probe v22", "PASS interior_ring_buffers_guards"]
    lines.extend(base.BASE_PASSES[:-1])
    ieee = struct.unpack("<Q", struct.pack("<d", struct.unpack("<f", struct.pack("<I", 0x3267))[0]))[0]
    lines.extend(("framebuffer_guest_fpscr 0x00000000",
                  "framebuffer_guest_fpscr_restored 0x00000000",
                  word("framebuffer_promote_inherited_lo", ieee & 0xFFFFFFFF),
                  word("framebuffer_promote_inherited_hi", ieee >> 32),
                  word("framebuffer_promote_ieee_lo", ieee & 0xFFFFFFFF),
                  word("framebuffer_promote_ieee_hi", ieee >> 32)))
    for case, (name, partial, expected) in enumerate(base.CASES):
        positions = (2576, 3096, 1072, 260) if partial else (520, 568, 3592, 3640)
        lines += [f"framebuffer_read_case 0x{case:08x}", f"RUN framebuffer_read_{name}"]
        for sample, pixel in enumerate(positions):
            value = 0x100C0804 if partial and sample >= 2 else expected
            if name == "pattern_passthrough":
                value = gamma.pattern(pixel)
            lines += [f"framebuffer_read_pixel 0x{pixel:08x}",
                      word("actual", value), word("expected", value)]
        lines.append(f"PASS framebuffer_read_{name}")
    for name in ("point", "line"):
        lines += [f"RUN framebuffer_mode_{name}", "framebuffer_mode_result 0x805b0009"]
        for pixel in (520, 568, 3592, 3640):
            lines += [f"framebuffer_mode_pixel 0x{pixel:08x}",
                      "actual 0x100c0804", "expected 0x100c0804"]
        lines.append(f"PASS framebuffer_mode_{name}")

    if scope:
        lines.append(gamma.SCOPE)
    for pass_name, mode in gamma.PASSES:
        lines += [f"RUN framebuffer_gamma_passthrough_{pass_name}",
                  word("framebuffer_gamma_mode", mode)]
        actuals, expecteds = [], []
        for label, pixels in (("inside", gamma.INSIDE), ("outside", gamma.OUTSIDE)):
            for index, pixel in enumerate(pixels):
                expected = gamma.pattern(pixel)
                actual = expected
                if actual_adjust is not None and pass_name == "srgb" and label == "inside" and index == 0:
                    actual = (actual + actual_adjust) & 0xFFFFFFFF
                if alpha_bad and pass_name == "srgb" and label == "inside" and index == 0:
                    actual ^= 0x01000000
                if outside_bad and pass_name == "srgb" and label == "outside" and index == 0:
                    actual ^= 1
                if expected_adjust is not None and pass_name == "srgb" and label == "inside" and index == 0:
                    expected ^= expected_adjust
                lines += [f"framebuffer_gamma_{label}_pixel 0x{pixel:08x}",
                          word("framebuffer_gamma_actual", actual),
                          word("framebuffer_gamma_expected", expected)]
                actuals.append(actual)
                expecteds.append(expected)
        max_rgb = max(abs(((a >> (8*c)) & 255) - ((e >> (8*c)) & 255))
                      for a,e in zip(actuals[:4], expecteds[:4]) for c in range(3))
        alpha_mismatches = sum(((a >> 24) & 255) != ((e >> 24) & 255)
                               for a,e in zip(actuals[:4], expecteds[:4]))
        outside_mismatches = sum(a != e for a,e in zip(actuals[4:], expecteds[4:]))
        summaries = [max_rgb, alpha_mismatches, outside_mismatches]
        if summary_override is not None and pass_name == "srgb":
            summaries[summary_override[0]] = summary_override[1]
        lines += [word("framebuffer_gamma_max_rgb_delta", summaries[0]),
                  word("framebuffer_gamma_alpha_mismatches", summaries[1]),
                  word("framebuffer_gamma_outside_mismatches", summaries[2])]
        lines.append(f"PASS framebuffer_gamma_passthrough_{pass_name}")
    if fail:
        lines.append("FAIL framebuffer_gamma_passthrough_srgb")
    if truncate:
        lines.pop()
    lines.append("PASS draw_probe")
    return ("\n".join(lines) + "\n").encode("ascii")


class FramebufferGammaReportTest(unittest.TestCase):
    def test_accepts_zero_and_one_rgb_rounding(self):
        result = gamma.verify(make_report())
        self.assertEqual(result["gamma_fetch_passes"], 2)
        self.assertEqual(result["gamma_fetch_pixel_samples"], 12)
        self.assertIn("not a Vita oracle", result["gamma_fetch_scope"])
        self.assertEqual(gamma.verify(make_report(actual_adjust=1))["status"], "PASS")

    def test_rejects_contract_and_provenance_failures(self):
        bad_reports = [
            make_report(expected_adjust=1),
            make_report(actual_adjust=2),
            make_report(alpha_bad=True),
            make_report(outside_bad=True),
            make_report(actual_adjust=1, summary_override=(0, 0)),
            make_report(summary_override=(1, 1)),
            make_report(summary_override=(2, 1)),
            make_report(scope=False),
            make_report(fail=True),
            make_report(truncate=True),
        ]
        for report in bad_reports:
            with self.subTest(report=report[-120:]):
                with self.assertRaises(ValueError):
                    gamma.verify(report)

    def test_rejects_duplicate_reordered_mode_and_unknown_records(self):
        raw = make_report().decode("ascii")
        linear = raw.index("RUN framebuffer_gamma_passthrough_linear")
        srgb = raw.index("RUN framebuffer_gamma_passthrough_srgb")
        final = raw.index("PASS framebuffer_gamma_passthrough_srgb") + len("PASS framebuffer_gamma_passthrough_srgb")
        linear_block, srgb_block = raw[linear:srgb], raw[srgb:final]
        reordered = raw[:linear] + srgb_block + linear_block + raw[final:]
        scope_line = gamma.SCOPE + "\n"
        misplaced_scope = raw.replace(scope_line, "", 1).replace(
            "RUN framebuffer_gamma_passthrough_linear\n",
            "RUN framebuffer_gamma_passthrough_linear\n" + scope_line, 1)
        sample_word = gamma.pattern(gamma.INSIDE[0])
        sample_pair = (word("framebuffer_gamma_actual", sample_word) + "\n" +
                       word("framebuffer_gamma_expected", sample_word))
        swapped_pair = (word("framebuffer_gamma_expected", sample_word) + "\n" +
                        word("framebuffer_gamma_actual", sample_word))
        edits = [
            raw.replace("RUN framebuffer_gamma_passthrough_srgb\n", "RUN framebuffer_gamma_passthrough_srgb\nRUN framebuffer_gamma_passthrough_srgb\n"),
            raw.replace("framebuffer_gamma_mode 0x00001000", "framebuffer_gamma_mode 0x08000000"),
            raw.replace("framebuffer_gamma_mode 0x00000000", "framebuffer_gamma_mode 0x00001000"),
            raw.replace("framebuffer_gamma_max_rgb_delta 0x00000000\n", "framebuffer_gamma_unknown 0x00000000\nframebuffer_gamma_max_rgb_delta 0x00000000\n"),
            raw.replace("SCOPE owned renderer gamma/fetch roundtrip contract; not a Vita oracle\n", ""),
            misplaced_scope,
            reordered,
            raw.replace(sample_pair, swapped_pair, 1),
            raw.replace("RUN framebuffer_gamma_passthrough_linear\n",
                        "RUN framebuffer_gamma_passthrough_linear\nunexpected pixel record\n", 1),
            raw.replace(scope_line, scope_line + scope_line, 1),
        ]
        for report in edits:
            with self.subTest(report=report[-140:]):
                with self.assertRaises(ValueError):
                    gamma.verify(report.encode("ascii"))

    def test_rejects_malformed_hex_value(self):
        report = make_report().replace(b"framebuffer_gamma_mode 0x00001000",
                                       b"framebuffer_gamma_mode 0x0000+000")
        with self.assertRaises(ValueError):
            gamma.verify(report)


if __name__ == "__main__":
    unittest.main()
