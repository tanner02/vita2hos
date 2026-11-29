"""Exercise the real pinned translator's captured-hint CLI, without GPU execution."""
from pathlib import Path
import subprocess
import sys
import tempfile

translator, shader = map(Path, sys.argv[1:])
with tempfile.TemporaryDirectory() as temporary:
    root = Path(temporary)
    hints, output = root / "attributes.tsv", root / "shader.glsl"
    command = [str(translator), "--single", str(shader), str(output), "--hints", str(hints)]
    hints.write_text("0 0 9 4 0\n0 16 9 2 4\n")
    run = subprocess.run(command, capture_output=True, text=True, timeout=15)
    assert run.returncode == 0, run.stderr
    assert "CAPTURE_HINTS count=2" in run.stdout and output.stat().st_size > 0
    for malformed in ["0 0 9 4", "0 0 9 4 0\nextra", "0 65536 9 4 0", "0 0 4294967296 4 0",
                      "0 0 -1 4 0", "0 0 9 4 0\n" * 17]:
        hints.write_text(malformed)
        run = subprocess.run(command, capture_output=True, timeout=15)
        assert run.returncode != 0, malformed
print("Captured hint replay and malformed hint rejection PASS")
