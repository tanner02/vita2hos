"""Verify owned framebuffer-read report contents; provenance/exit are separate."""
import argparse
import json
from pathlib import Path
import re


CASES = (
    ("passthrough", False, 0x100C0804),
    ("list2_u16", False, 0x40302010),
    ("list2_u32", False, 0x40302010),
    ("split2_u16", False, 0x40302010),
    ("split2_u32", False, 0x40302010),
    ("partial_list2", True, 0x40302010),
    ("partial_list4", True, 0xFFC08040),
    ("strip2", True, 0x40302010),
    ("strip_cw", True, 0x20181008),
    ("strip_ccw", True, 0x20181008),
    ("fan2", True, 0x40302010),
    ("fan_cw", True, 0x20181008),
    ("fan_ccw", True, 0x20181008),
    ("instance2", False, 0x40302010),
    ("passthrough256", False, 0x100C0804),
)


def verify(raw):
    lines = raw.decode("ascii").splitlines()
    if not lines or not re.fullmatch(r"draw_probe v[0-9]+", lines[0]):
        raise ValueError("Expected draw_probe report")
    if any("FAIL" in line for line in lines) or lines[-1] != "PASS draw_probe":
        raise ValueError("Probe failed or did not finish")
    relevant = [line for line in lines if "framebuffer_read" in line]
    expected_relevant = []
    for case, (name, partial, expected) in enumerate(CASES):
        expected_relevant += [f"framebuffer_read_case 0x{case:08x}",
                              "RUN framebuffer_read_" + name]
        positions = (2576, 3096, 1072, 260) if partial else (520, 568, 3592, 3640)
        expected_relevant += [f"framebuffer_read_pixel 0x{pixel:08x}" for pixel in positions]
        expected_relevant += ["PASS framebuffer_read_" + name]
        start = lines.index(f"framebuffer_read_case 0x{case:08x}")
        # Check all actual/expected words, adjacent to the identified sample.
        for sample, pixel in enumerate(positions):
            value = 0x100C0804 if partial and sample >= 2 else expected
            offset = start + 2 + sample * 3
            wanted = [f"framebuffer_read_pixel 0x{pixel:08x}",
                      f"actual 0x{value:08x}", f"expected 0x{value:08x}"]
            if lines[offset:offset + 3] != wanted:
                raise ValueError(f"Wrong/missing exact sample: {name}/{sample}")
    if relevant != expected_relevant:
        raise ValueError("Missing, repeated, unordered or unknown framebuffer-read record")
    return {"status": "PASS", "cases": len(CASES), "pixel_samples": len(CASES) * 4,
            "scope": "Owned GXP derivative backend read ordering; report contents only; no Vita validity/equivalence claim"}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.report.read_bytes()), indent=2))
