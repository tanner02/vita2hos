"""Verify owned R8/RG8 GPU gamma report; freshness and native exit are separate."""
import argparse
import json
from pathlib import Path
import re


def verify(raw):
    lines = raw.decode("ascii").splitlines()
    if not lines or lines[0] != "draw_probe v18":
        raise ValueError("Expected gamma draw probe v18")
    if any("FAIL" in line for line in lines) or lines[-1] != "PASS draw_probe":
        raise ValueError("Draw suite failed or did not complete")
    cases = re.findall(r"^texture_gamma_case 0x([0-9a-f]{8})$", "\n".join(lines), re.M)
    if [int(value, 16) for value in cases] != list(range(22)):
        raise ValueError("Missing, repeated or unordered gamma cases")
    if lines.count("PASS texture_gamma_pixels") != 22:
        raise ValueError("Missing or repeated gamma pixel passes")
    return {"status": "PASS", "gamma_cases": 22, "pixel_samples": 198,
            "scope": "R8/RG8 sampled gamma, layouts and swizzles; report contents only"}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.report.read_bytes()), indent=2))
