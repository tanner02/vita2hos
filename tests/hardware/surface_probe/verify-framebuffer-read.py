"""Verify owned framebuffer-read report contents; provenance/exit are separate."""
import argparse
import json
from pathlib import Path
import re
import struct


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
    ("pattern_passthrough", False, None),
)


BASE_PASSES = (
    'PASS render_target_driver_memory',
    'PASS framebuffer_switch 0x00000000',
    'PASS framebuffer_switch 0x00000001',
    'PASS framebuffer_switch 0x00000002',
    'PASS null_color_scene',
    'PASS multisample_2x_preservation',
    'PASS multisample_4x_preservation',
    'PASS multisample_restore_1x',
    'PASS background_depth_roundtrip',
    'PASS shader_red',
    'PASS color_surface_gamma_rgb_alpha_and_reset',
    'PASS color_clip_unaligned',
    'PASS color_clip_single_pixel',
    'PASS color_clip_empty',
    'PASS color_clip_masked_coordinates',
    'PASS color_clip_full_reset',
    'PASS color_clip_scene_snapshot',
    'PASS color_clip_region_intersection',
    'PASS color_clip_depth_outside_store',
    'PASS blend_straight_alpha',
    'PASS blend_premultiplied_alpha',
    'PASS blend_additive',
    'PASS blend_write_mask_ra',
    'PASS msaa_2x_coverage_depth_resolve',
    'PASS msaa_4x_coverage_depth_resolve',
    'PASS msaa_restore_1x_coverage_depth',
    'PASS depth_only_occlusion',
    'PASS stencil_replace',
    'PASS texture_quadrants',
    'PASS texture_update',
    'PASS texture_positive_viewport',
    'PASS texture_both_axes',
    'PASS texture_negative_x',
    'PASS texture_restore_viewport',
    'PASS vertex_fetch_u8',
    'PASS vertex_fetch_s8',
    'PASS vertex_fetch_u16',
    'PASS vertex_fetch_s16',
    'PASS vertex_fetch_u8n',
    'PASS vertex_fetch_s8n',
    'PASS vertex_fetch_u16n',
    'PASS vertex_fetch_s16n',
    'PASS vertex_fetch_f16',
    'PASS vertex_fetch_f32',
    'PASS draw_probe',
)

def verify(raw):
    lines = raw.decode("ascii").splitlines()
    if not lines or lines[0] != "draw_probe v22":
        raise ValueError("Expected framebuffer-read draw v22 report")
    if any("FAIL" in line for line in lines) or lines[-1] != "PASS draw_probe":
        raise ValueError("Probe failed or did not finish")
    if lines.count("PASS interior_ring_buffers_guards") != 1:
        raise ValueError("Missing or repeated command ring guard proof")
    for tag in BASE_PASSES:
        if lines.count(tag) != 1:
            raise ValueError("Missing or repeated base check: " + tag)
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
            if name == "pattern_passthrough":
                x, y = pixel % 64, pixel // 64
                value = 0x40000000 | ((y + 1) << 16) | ((x + 1) << 8) | ((x + 2 * y) % 127 + 1)
            offset = start + 2 + sample * 3
            wanted = [f"framebuffer_read_pixel 0x{pixel:08x}",
                      f"actual 0x{value:08x}", f"expected 0x{value:08x}"]
            if lines[offset:offset + 3] != wanted:
                raise ValueError(f"Wrong/missing exact sample: {name}/{sample}")
    if relevant != expected_relevant:
        raise ValueError("Missing, repeated, unordered or unknown framebuffer-read record")
    mode_lines = [line for line in lines if "framebuffer_mode" in line]
    expected_modes = []
    for name in ("point", "line"):
        tag = "RUN framebuffer_mode_" + name
        expected_modes += [tag, "framebuffer_mode_result 0x805b0009"]
        start = lines.index(tag)
        for sample, pixel in enumerate((520, 568, 3592, 3640)):
            expected_modes += [f"framebuffer_mode_pixel 0x{pixel:08x}"]
            wanted = [f"framebuffer_mode_pixel 0x{pixel:08x}",
                      "actual 0x100c0804", "expected 0x100c0804"]
            if lines[start + 2 + sample * 3:start + 5 + sample * 3] != wanted:
                raise ValueError("Changed pixel after refused polygon mode: " + name)
        expected_modes += ["PASS framebuffer_mode_" + name]
    if mode_lines != expected_modes:
        raise ValueError("Missing, unordered or repeated polygon-mode refusal")
    def word(name):
        values = re.findall(r"^" + re.escape(name) + r" 0x([0-9a-f]{8})$", "\n".join(lines), re.M)
        if len(values) != 1:
            raise ValueError("Missing or repeated CPU environment word: " + name)
        return int(values[0], 16)
    fp = word("framebuffer_guest_fpscr")
    if word("framebuffer_guest_fpscr_restored") != fp:
        raise ValueError("CPU environment was not restored")
    inherited = word("framebuffer_promote_inherited_lo") | word("framebuffer_promote_inherited_hi") << 32
    preserved = word("framebuffer_promote_ieee_lo") | word("framebuffer_promote_ieee_hi") << 32
    expected_double = struct.unpack("<Q", struct.pack("<d", struct.unpack("<f", struct.pack("<I", 0x3267))[0]))[0]
    if preserved != expected_double or inherited != (0 if fp & (1 << 24) else expected_double):
        raise ValueError("Unexpected subnormal promotion behavior")
    return {"status": "PASS", "cases": len(CASES) + 2, "render_cases": len(CASES),
            "refused_polygon_modes": 2, "pixel_samples": len(CASES) * 4 + 8,
            "cpu_fpscr": f"0x{fp:08x}", "cpu_flush_to_zero": bool(fp & (1 << 24)),
            "subnormal_promotion_loses_bits": inherited != preserved,
            "scope": "Owned GXP derivative backend read ordering; report contents only; no Vita validity/equivalence claim"}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.report.read_bytes()), indent=2))
