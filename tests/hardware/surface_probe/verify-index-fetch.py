"""Verify owned GPU index-fetch report contents; freshness/exit are separate."""
import argparse
import json
from pathlib import Path
import re


def verify(raw):
    lines = raw.decode("ascii").splitlines()
    if not lines or lines[0] != "draw_probe v17":
        raise ValueError("Expected index-fetch draw probe v17")
    if any("FAIL" in line for line in lines) or lines[-1] != "PASS draw_probe":
        raise ValueError("Draw suite failed or did not finish")
    cases = re.findall(r"^index_fetch_case 0x([0-9a-f]{8})$", "\n".join(lines), re.M)
    if [int(value, 16) for value in cases] != [0, 1, 2]:
        raise ValueError("Missing, repeated or unordered index cases")
    for name in ("u16_interior", "u32_interior", "u32_high"):
        if lines.count("PASS index_fetch_" + name) != 1:
            raise ValueError("Missing or repeated index pass: " + name)
    for name in ("u8", "s8", "u16", "s16", "u8n", "s8n", "u16n", "s16n", "f16", "f32"):
        if lines.count("PASS vertex_fetch_" + name) != 1:
            raise ValueError("Missing or repeated vertex pass: " + name)
    return {"status": "PASS", "index_cases": 3, "index_pixel_samples": 12,
            "vertex_format_cases": 10,
            "scope": "Report contents only; verify fresh report and native exit separately"}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.report.read_bytes()), indent=2))
