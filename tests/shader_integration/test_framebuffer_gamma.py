"""Check framebuffer-read sRGB decoding through the real GXP translator.

The derivative retains the shipped clear fragment program but has no primary
instructions. Translation checks the generated typed control block and verifies
that the opt-in framebuffer-read path decodes RGB while leaving the old path
free of the new conversion. Pixel execution is covered by the separate Mesa
oracle; this test does not claim Vita execution.
"""
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

tool, fixture = sys.argv[1:]
original = Path(fixture).read_bytes()
assert original[:4] == b"GXP\0" and len(original) >= 156
flags = struct.unpack_from("<I", original, 20)[0]
assert flags & 1  # fragment stage

with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    data = bytearray(original)
    # Keep the native color / prior-color behavior under test_framebuffer_read's
    # same empty-primary derivative. No primary or FRAGCOLOR instructions are
    # introduced by this test.
    struct.pack_into("<I", data, 20, flags | 0xC0)
    struct.pack_into("<I", data, 60, 0)
    program = root / "framebuffer-gamma.gxp"
    program.write_bytes(data)
    hints = root / "empty-hints.tsv"
    hints.write_bytes(b"")

    outputs = {}
    for enabled in (False, True):
        output = root / ("enabled.glsl" if enabled else "disabled.glsl")
        args = [tool, "--single", str(program), str(output), "--hints", str(hints)]
        if enabled:
            args.append("--framebuffer-read")
        result = subprocess.run(args, text=True, capture_output=True, timeout=30)
        assert result.returncode == 0, result.stderr
        text = output.read_text()
        outputs[enabled] = text
        assert "frag_output_finalize();" in text
        assert ("FRAMEBUFFER_READ texture_barrier=1 interlock=0" in result.stdout) == enabled

    enabled_text, disabled_text = outputs[True], outputs[False]
    assert "imageLoad(f_colorAttachment" in enabled_text
    assert "imageLoad(f_colorAttachment" not in disabled_text

    # SPIRV-Cross emits the runtime's typed std140 binding-3 block. The first
    # six float members have 4-byte std140 scalar alignment, so member order
    # gives color_surface_gamma byte offset 20 without explicit offset syntax.
    block = re.search(
        r"layout\s*\((?=[^)]*\bbinding\s*=\s*3\b)(?=[^)]*\bstd140\b)[^)]*\)\s*"
        r"uniform\s+\w+\s*\{([^}]*)\}", enabled_text, re.S)
    assert block, "runtime fragment-control std140 binding-3 block missing"
    members = re.findall(r"\bfloat\s+(\w+)\s*;", block.group(1))
    assert members[:6] == ["back_disabled", "front_disabled", "writing_mask",
                           "use_raw_image", "res_multiplier", "color_surface_gamma"]
    assert re.search(r"\.color_surface_gamma\s*>\s*0\.5", enabled_text)
    assert not re.search(r"\.color_surface_gamma\s*>\s*0\.5", disabled_text)

    # The translation patch must decode attachment RGB conditionally as sRGB,
    # while preserving alpha verbatim. Keep checks tied to the generated
    # expression structure rather than hardcoding one whole GLSL line.
    assert "pow(" in enabled_text
    assert "color_surface_gamma" in enabled_text
    assert "f_colorAttachment" in enabled_text
    assert "pow(" not in disabled_text

    assert program.read_bytes() == data and Path(fixture).read_bytes() == original
print("offline framebuffer gamma translation PASS")
