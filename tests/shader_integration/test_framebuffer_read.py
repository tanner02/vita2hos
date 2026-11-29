"""Check the opt-in offline framebuffer-read path with an owned derivative.

This tests translation only. Empty primary code preserves the initial output
register, making the old zero fallback distinguishable from a framebuffer read.
It does not claim that this derivative is executable on a Vita.
"""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

tool, fixture = sys.argv[1:]
original = Path(fixture).read_bytes()
assert original[:4] == b"GXP\0" and len(original) >= 156
with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    data = bytearray(original)
    flags = struct.unpack_from("<I", data, 20)[0]
    assert flags & 1  # fragment stage
    struct.pack_into("<I", data, 20, flags | 0xC0)  # native color + prior color
    struct.pack_into("<I", data, 60, 0)  # no primary instructions
    program = root / "previous-color.gxp"
    program.write_bytes(data)
    hints = root / "empty-hints.tsv"
    hints.write_bytes(b"")
    for enabled in (False, True):
        output = root / ("enabled.glsl" if enabled else "fallback.glsl")
        args = [tool, "--single", str(program), str(output), "--hints", str(hints)]
        if enabled:
            args.append("--framebuffer-read")
        result = subprocess.run(args, text=True, capture_output=True, timeout=30)
        assert result.returncode == 0, result.stderr
        text = output.read_text()
        assert ("imageLoad(f_colorAttachment" in text) == enabled
        assert ("layout(binding = 0, rgba8)" in text) == enabled
        assert "beginInvocationInterlock" not in text
        assert "endInvocationInterlock" not in text
        assert "frag_output_finalize();" in text
        assert ("FRAMEBUFFER_READ texture_barrier=1 interlock=0" in result.stdout) == enabled
    assert program.read_bytes() == data and Path(fixture).read_bytes() == original
print("offline previous-color read and zero-fallback distinction PASS")
