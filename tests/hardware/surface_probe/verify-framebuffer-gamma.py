"""Verify optional owned framebuffer gamma/fetch report contents only."""
import argparse
import importlib.util
import json
from pathlib import Path
import re


BASE_PATH = Path(__file__).with_name("verify-framebuffer-read.py")
_SPEC = importlib.util.spec_from_file_location("framebuffer_read_verifier", BASE_PATH)
_BASE = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(_BASE)

SCOPE = "SCOPE owned renderer gamma/fetch roundtrip contract; not a Vita oracle"
PASSES = (("linear", 0), ("srgb", 0x1000))
INSIDE = (2600, 3120, 3640, 2364)
OUTSIDE = (1032, 3088)


def pattern(pixel):
    x, y = pixel % 64, pixel // 64
    return 0x40000000 | ((y + 1) << 16) | ((x + 1) << 8) | ((x + 2 * y) % 127 + 1)


def _word(line, label):
    match = re.fullmatch(re.escape(label) + r" 0x([0-9a-f]{8})", line)
    if not match:
        raise ValueError("Malformed gamma report value: " + label)
    return int(match.group(1), 16)


def verify(raw):
    # Keep every legacy framebuffer-read assertion in force.
    result = _BASE.verify(raw)
    lines = raw.decode("ascii").splitlines()
    if lines.count(SCOPE) != 1:
        raise ValueError("Missing or repeated gamma/fetch scope declaration")
    first_run = lines.index("RUN framebuffer_gamma_passthrough_linear") if "RUN framebuffer_gamma_passthrough_linear" in lines else -1
    if first_run < 0 or lines.index(SCOPE) > first_run or first_run >= len(lines) - 1:
        raise ValueError("Gamma scope must precede the gamma section")
    if lines.index("PASS framebuffer_gamma_passthrough_srgb") >= lines.index("PASS draw_probe"):
        raise ValueError("Gamma section must finish before the final base pass")

    relevant = [line for line in lines if "framebuffer_gamma" in line]
    cursor = 0

    def take(expected):
        nonlocal cursor
        if cursor >= len(relevant) or relevant[cursor] != expected:
            raise ValueError("Missing, duplicate, reordered or unknown gamma record: " + expected)
        cursor += 1

    def value(label):
        nonlocal cursor
        if cursor >= len(relevant):
            raise ValueError("Truncated gamma report value: " + label)
        result = _word(relevant[cursor], label)
        cursor += 1
        return result

    for name, mode in PASSES:
        take(f"RUN framebuffer_gamma_passthrough_{name}")
        if value("framebuffer_gamma_mode") != mode:
            raise ValueError("Unexpected gamma mode for " + name)
        actuals = []
        expecteds = []
        for label, pixels in (("inside", INSIDE), ("outside", OUTSIDE)):
            for pixel in pixels:
                take(f"framebuffer_gamma_{label}_pixel 0x{pixel:08x}")
                expected = pattern(pixel)
                actual = value("framebuffer_gamma_actual")
                reported_expected = value("framebuffer_gamma_expected")
                if reported_expected != expected:
                    raise ValueError(f"Wrong expected seed value for pixel {pixel}")
                actuals.append(actual)
                expecteds.append(expected)
        max_rgb_delta = 0
        alpha_mismatches = 0
        outside_mismatches = 0
        for actual, expected in zip(actuals[:len(INSIDE)], expecteds[:len(INSIDE)]):
            for channel in range(3):
                max_rgb_delta = max(max_rgb_delta,
                                    abs(((actual >> (8 * channel)) & 255) -
                                        ((expected >> (8 * channel)) & 255)))
            if ((actual >> 24) & 255) != ((expected >> 24) & 255):
                alpha_mismatches += 1
        for actual, expected in zip(actuals[len(INSIDE):], expecteds[len(INSIDE):]):
            if actual != expected:
                outside_mismatches += 1
        summaries = [
            value(label) for label in ("framebuffer_gamma_max_rgb_delta",
                                       "framebuffer_gamma_alpha_mismatches",
                                       "framebuffer_gamma_outside_mismatches")
        ]
        if summaries != [max_rgb_delta, alpha_mismatches, outside_mismatches]:
            raise ValueError("Gamma summary does not match reported pixel samples")
        if max_rgb_delta > 1 or alpha_mismatches or outside_mismatches:
            raise ValueError("Gamma passthrough samples violate byte-preservation contract")
        take(f"PASS framebuffer_gamma_passthrough_{name}")
    if cursor != len(relevant):
        raise ValueError("Unknown trailing gamma report records")
    section_start = lines.index(SCOPE)
    section_end = lines.index("PASS framebuffer_gamma_passthrough_srgb") + 1
    if lines[section_start:section_end] != [SCOPE] + relevant:
        raise ValueError("Interleaved or misplaced records in gamma section")

    result.update({"gamma_fetch_passes": 2, "gamma_fetch_pixel_samples": 12,
                   "gamma_fetch_scope": "Owned renderer gamma/fetch roundtrip contract; report contents only; not a Vita oracle"})
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.report.read_bytes()), indent=2))
