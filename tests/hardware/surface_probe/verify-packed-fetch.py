"""Verify packed-input draw report contents; provenance/exit are separate."""
import argparse
import json
from pathlib import Path
import re


def verify(raw):
    lines = raw.decode("ascii").splitlines()
    if not lines or lines[0] != "draw_probe v20":
        raise ValueError("Expected packed-input draw v20")
    if any("FAIL" in line for line in lines) or lines[-1] != "PASS draw_probe":
        raise ValueError("Probe failed or did not finish")
    cases = re.findall(r"^packed_fetch_case 0x([0-9a-f]{8})$", "\n".join(lines), re.M)
    if [int(value, 16) for value in cases] != list(range(6)):
        raise ValueError("Missing, repeated or unordered packed-input case")
    for case in ("f32_typed", "f32_register", "f16_register", "u16_register", "u8_register", "s8_register"):
        if lines.count("PASS packed_fetch_" + case) != 1:
            raise ValueError("Missing or repeated pass: " + case)
    return {"status": "PASS", "input_cases": 6, "pixel_samples": 24,
            "scope": "Register fetch/reassembly with the pinned fixture's USSE instructions; report contents only"}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.report.read_bytes()), indent=2))
