"""Add a layout-neutral friend declaration in a build-owned SDK header copy."""
import argparse
from pathlib import Path

def prepare(source):
    marker = "class DekoCompiler\n{\n"
    declaration = "\tfriend bool v2h_uam_output(const DekoCompiler &, void *, uint32_t, uint32_t *);\n"
    source = source.replace("\r\n", "\n")
    if source.count(marker) != 1 or "v2h_uam_output" in source:
        raise ValueError("UAM class declaration changed; review SDK update")
    return source.replace(marker, marker + declaration, 1)

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    result = prepare(args.source.read_text())
    args.output.parent.mkdir(parents=True, exist_ok=True)
    if not args.output.exists() or args.output.read_text() != result:
        with args.output.open("w", newline="\n") as stream:
            stream.write(result)
