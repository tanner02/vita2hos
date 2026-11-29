"""Verify cache invalidation follows dependency bytes and backend identity."""
from pathlib import Path
import subprocess
import tempfile

script = Path(__file__).resolve().parents[2] / "cmake/WriteGxpCacheRevision.cmake"
with tempfile.TemporaryDirectory(prefix="vita2hos-gxp-revision-") as temporary:
    root = Path(temporary)
    first, second = root / "translator.a", root / "adapter.cpp"
    first.write_bytes(b"owned archive bytes")
    second.write_bytes(b"owned source bytes")
    listing, output = root / "inputs.cmake", root / "revision.c"

    def generate(backend="a" * 64):
        listing.write_text(f'set(backend "{backend}")\nset(inputs "{first.as_posix()}" "{second.as_posix()}")\n')
        return subprocess.run(["cmake", f"-DINPUT_LIST={listing}", f"-DOUTPUT={output}", "-P", str(script)],
                              capture_output=True, text=True)

    assert generate().returncode == 0
    initial = output.read_bytes()
    stamp = output.stat().st_mtime_ns
    assert generate().returncode == 0 and output.read_bytes() == initial
    assert output.stat().st_mtime_ns == stamp
    second.write_bytes(b"changed source bytes")
    assert generate().returncode == 0 and output.read_bytes() != initial
    second.write_bytes(b"owned source bytes")
    first.write_bytes(b"changed compiled translator")
    assert generate().returncode == 0 and output.read_bytes() != initial
    first.write_bytes(b"owned archive bytes")
    assert generate("b" * 64).returncode == 0 and output.read_bytes() != initial
    first = root / "relocated-identical.a"
    first.write_bytes(b"owned archive bytes")
    assert generate().returncode == 0 and output.read_bytes() == initial
    first.unlink()
    assert generate().returncode != 0
    assert output.read_bytes() == initial
    first.write_bytes(b"owned archive bytes")
    assert generate("invalid").returncode != 0
print("GXP cache revision: archive/source/backend invalidation, relocation independence, stable rebuild and missing-input failure PASS")
