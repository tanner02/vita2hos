"""Decode one exact V2GXPK01 input identity; this does not execute a shader."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct

MAX_IDENTITY_BYTES = 33 + 2 * (64 + 524288) + 16 * 16

def decode(raw):
    if len(raw) > MAX_IDENTITY_BYTES:
        raise ValueError("Identity exceeds producer bounds")
    if not raw.startswith(b"V2GXPK01:") or not re.fullmatch(rb"[0-9a-f]+", raw[9:]):
        raise ValueError("Invalid identity prefix or hex encoding")
    if len(raw) < 33:
        raise ValueError("Truncated identity header")
    size, count, name_size = struct.unpack("<III", bytes.fromhex(raw[9:33].decode("ascii")))
    if not 156 <= size <= 524288 or count > 16 or not 1 <= name_size <= 64:
        raise ValueError("Invalid identity dimensions")
    if len(raw) != 33 + 2 * (name_size + size) + 16 * count:
        raise ValueError("Truncated or trailing identity data")
    payload = bytes.fromhex(raw[33:].decode("ascii"))
    name, gxp = payload[:name_size], payload[name_size:name_size + size]
    if gxp[:4] != b"GXP\0" or struct.unpack_from("<I", gxp, 8)[0] != size:
        raise ValueError("GXP header disagrees with captured identity")
    attributes = []
    for i in range(count):
        location, encoding = struct.unpack_from("<II", payload, name_size + size + 8 * i)
        attributes.append({"stream_index": location & 65535, "offset": location >> 16,
                           "format": encoding & 255, "components": (encoding >> 8) & 255,
                           "register_index": encoding >> 16,
                           "packed_words": [location, encoding]})
    return gxp, {"identity_sha1": hashlib.sha1(raw).hexdigest(),
                 "identity_sha256": hashlib.sha256(raw).hexdigest(),
                 "identity_bytes": len(raw), "gxp_sha256": hashlib.sha256(gxp).hexdigest(),
                 "gxp_bytes": size, "name_hex": name.hex(),
                 "name": name.decode("ascii", errors="backslashreplace"),
                 "attributes": attributes,
                 "scope": "Exact captured bytes/hints; shader validity and draw usage are not established"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("identity", type=Path)
    parser.add_argument("--output", type=Path, required=True, help="New directory; never overwritten")
    args = parser.parse_args()
    with args.identity.open("rb") as source:
        gxp, metadata = decode(source.read(MAX_IDENTITY_BYTES + 1))
    args.output.mkdir(parents=True, exist_ok=False)
    (args.output / "shader.gxp").write_bytes(gxp)
    (args.output / "input.json").write_text(json.dumps(metadata, indent=2) + "\n")
    hints = "".join("\t".join(str(a[key]) for key in
                    ["stream_index", "offset", "format", "components", "register_index"]) + "\n"
                    for a in metadata["attributes"])
    (args.output / "attributes.tsv").write_text(hints)
    print(json.dumps(metadata, indent=2))


if __name__ == "__main__":
    main()
