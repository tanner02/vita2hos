"""Decode a bounded V2GXD001 draw-state record; no shader/GPU execution."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import re
import struct

METADATA_SIZE, PREFIX_LIMIT, TEXTURE_PREFIX_LIMIT = 2600, 65536, 131072
MAX_SIZE = 60 + METADATA_SIZE + 2 * PREFIX_LIMIT
MAX_INPUT_SIZE = 24 + 51 * 16 + 32 * TEXTURE_PREFIX_LIMIT + 19 * PREFIX_LIMIT
COLOR_HEADER_SIZE, COLOR_MAX_BYTES = 48, 32 * 1024 * 1024
MAX_COLOR_SIZE = COLOR_HEADER_SIZE + COLOR_MAX_BYTES


def _decode_color(raw, state, *, after):
    """Decode a bounded raw-UNORM color sidecar for one draw phase.

    The producer queues a phase-specific GPU copy and writes the sidecar after
    GPU idle. Decoding validates structure and draw correlation; it cannot
    establish that ordering or prove GPU completion. Payload bytes, including
    row padding, are returned as-is.
    """
    if not COLOR_HEADER_SIZE <= len(raw) <= MAX_COLOR_SIZE:
        raise ValueError("Invalid color sidecar size")
    magic, epoch, index, width, height, pitch, fmt, gamma, size, reserved = struct.unpack_from("<8sQ8I", raw)
    expected_magic = b"V2GXA001" if after else b"V2GXC001"
    if magic != expected_magic or reserved != 0:
        raise ValueError("Invalid color sidecar header")
    if not 1 <= width <= 4096 or not 1 <= height <= 4096 or index >= 128:
        raise ValueError("Invalid color sidecar dimensions or index")
    if pitch < width * 4 or pitch % 64 or pitch * height > COLOR_MAX_BYTES:
        raise ValueError("Invalid color sidecar pitch or extent")
    if fmt != 1 or gamma not in (0, 1) or size != pitch * height:
        raise ValueError("Unsupported or inconsistent color sidecar layout")
    if len(raw) != COLOR_HEADER_SIZE + size:
        raise ValueError("Incomplete or trailing color sidecar payload")
    if f"{epoch:016x}" != state["epoch"] or index != state["index"]:
        raise ValueError("Color sidecar belongs to another draw")
    if width != state["width"] or height != state["height"]:
        raise ValueError("Color sidecar dimensions disagree with draw state")
    phase = "after" if after else "before"
    scope = ("Attachment pixels copied by a GPU command queued after all primitives of the selected guest draw; "
             "sidecar written postidle; decoder does not prove ordering or GPU completion" if after else
             "Attachment pixels copied by a GPU command queued before draw color; "
             "sidecar written after idle; decoder does not establish ordering or prove GPU completion")
    metadata = dict(width=width, height=height, pitch=pitch, format="raw-rgba8",
                    format_id=fmt, gamma=gamma, gamma_scope="render-attachment",
                    bytes=size, phase=phase, scope=scope)
    return metadata, raw[COLOR_HEADER_SIZE:]


def decode_color(raw, state):
    """Decode a bounded V2GXC001 raw-UNORM pre-draw color sidecar."""
    return _decode_color(raw, state, after=False)


def decode_after_color(raw, state):
    """Decode a bounded V2GXA001 raw-UNORM post-draw color sidecar."""
    return _decode_color(raw, state, after=True)


def decode_inputs(raw, state):
    if not 24 <= len(raw) <= MAX_INPUT_SIZE:
        raise ValueError("Invalid input sidecar size")
    magic, epoch, index, count = struct.unpack_from('<8sQII', raw)
    if magic not in (b'V2GXI001', b'V2GXI002') or not 1 <= count <= 51 or index >= 128:
        raise ValueError("Invalid input sidecar header")
    version = 1 if magic == b'V2GXI001' else 2
    max_size = 24 + count * 16 + (min(count, 32) * TEXTURE_PREFIX_LIMIT if version == 2 else 0) + \
        (count - (min(count, 32) if version == 2 else 0)) * PREFIX_LIMIT
    if len(raw) > max_size:
        raise ValueError("Input sidecar exceeds versioned size bound")
    if f'{epoch:016x}' != state['epoch'] or index != state['index']:
        raise ValueError("Input sidecar belongs to another draw")
    cursor, entries, payloads, seen = 24, [], [], set()
    names = {1: 'vertex-stream', 2: 'indices', 3: 'vertex-common', 4: 'fragment-common', 5: 'texture-source'}
    for _ in range(count):
        if cursor + 16 > len(raw):
            raise ValueError("Truncated input descriptor")
        kind, unit, full, stored = struct.unpack_from('<4I', raw, cursor)
        cursor += 16
        if kind not in names or (kind, unit) in seen:
            raise ValueError("Invalid or repeated input kind/unit")
        if (kind == 1 and unit >= len(state['streams'])) or (kind == 2 and unit != 0) or (kind in (3, 4) and unit != kind - 1):
            raise ValueError("Invalid input unit")
        limit = TEXTURE_PREFIX_LIMIT if version == 2 and kind == 5 else PREFIX_LIMIT
        if stored != min(full, limit) or cursor + stored > len(raw):
            raise ValueError("Incomplete or inconsistent input prefix")
        if kind == 2:
            call = state['call']
            # Vita index formats: U16=0, U32=0x01000000.
            if call['index_format'] not in (0, 0x01000000) or full != call['index_count'] * (2 if call['index_format'] == 0 else 4):
                raise ValueError("Index payload disagrees with draw request")
        if kind == 3 and full != 36:
            raise ValueError("Unexpected vertex common-uniform layout")
        if kind == 4 and full not in (20, 24):
            raise ValueError("Unexpected fragment common-uniform layout")
        if kind == 5:
            texture = next((t for t in state.get('textures', []) if t['slot'] == unit), None)
            if unit >= 32 or texture is None or texture['layout'][0] or not full or full != texture['layout'][8]:
                raise ValueError("Texture prefix disagrees with captured layout")
        data = raw[cursor:cursor + stored]
        cursor += stored
        seen.add((kind, unit))
        entries.append(dict(kind=names[kind], unit=unit, size=full, saved=stored,
                            sidecar_version=version,
                            truncated=stored < full, sha256=hashlib.sha256(data).hexdigest()))
        payloads.append(data)
    if cursor != len(raw):
        raise ValueError("Trailing input sidecar bytes")
    return entries, payloads


def decode(raw):
    if not 60 <= len(raw) <= MAX_SIZE:
        raise ValueError("Invalid record size")
    magic, epoch, index, size, vf, ff, vs, fs, *call = struct.unpack_from("<8sQ11I", raw)
    if magic != b"V2GXD001" or index >= 128 or size != METADATA_SIZE:
        raise ValueError("Invalid record header")
    if vs != min(vf, PREFIX_LIMIT) or fs != min(ff, PREFIX_LIMIT) or len(raw) != 60 + size + vs + fs:
        raise ValueError("Incomplete or inconsistent uniform prefixes")
    metadata = raw[60:60 + size]
    cursor = 0

    def words(count):
        nonlocal cursor
        values = list(struct.unpack_from("<" + "I" * count, metadata, cursor))
        cursor += count * 4
        return values

    result = dict(zip(["context", "target", "vertex_program", "fragment_program"], words(4)))
    for name in ["vertex_identity", "fragment_identity"]:
        text = metadata[cursor:cursor + 40]
        cursor += 40
        if text != bytes(40) and not re.fullmatch(rb"[0-9a-f]{40}", text):
            raise ValueError("Invalid creation-time identity")
        result[name] = text.decode("ascii") if text != bytes(40) else None
    result["blend"] = dict(zip(["mask", "color_func", "alpha_func", "color_src", "color_dst", "alpha_src", "alpha_dst"], words(7)))
    result["native_blend"] = words(6)
    native = {name: words(8) for name in ["color", "color_write", "depth", "rasterizer"]}
    sizes = words(4)
    if any(n > 32 for n in sizes):
        raise ValueError("Invalid opaque SDK state size")
    result["native_state"] = {name: struct.pack("<8I", *values)[:n].hex()
                              for (name, values), n in zip(native.items(), sizes)}
    result["blend_enabled"] = words(1)[0]
    result["viewport_words"] = words(6)
    result["viewport"] = [x if math.isfinite(x) else None
                          for x in struct.unpack("<6f", struct.pack("<6I", *result["viewport_words"]))]
    result.update(zip(["viewport_flags", "width", "height", "front_disabled", "back_disabled", "two_sided"], words(6)))
    result["used_textures"], result["expected_textures"] = words(2)
    descriptors = [words(4) for _ in range(32)]
    layouts = [words(10) for _ in range(32)]
    result["textures"] = [{"slot": i, "descriptor": descriptors[i], "layout": layouts[i]}
                          for i in range(32) if (result["used_textures"] | result["expected_textures"]) & (1 << i)]
    result["yuv_profiles"] = words(2)
    stream_count = words(1)[0]
    strides, sources = words(16), words(16)
    result["streams"] = [{"stride": a, "index_source": b} for a, b in zip(strides, sources)][:stream_count]
    scissor_count = words(1)[0]
    scissors = [words(4) for _ in range(4)]
    if stream_count > 16 or scissor_count > 4:
        raise ValueError("Invalid stream/scissor counts")
    result["scissors"] = scissors[:scissor_count]
    for stage, full, saved in [("vertex", vf, vs), ("fragment", ff, fs)]:
        lengths, offsets, total = words(15), words(15), words(1)[0]
        if total != full or any(n and offset + n > total for n, offset in zip(lengths, offsets)):
            raise ValueError("Uniform layout exceeds its staged allocation")
        result[stage + "_uniforms"] = {"size": total, "saved": saved, "truncated": saved < total,
                                      "lengths": lengths, "offsets": offsets}
    if cursor != METADATA_SIZE:
        raise ValueError("Unknown metadata layout")
    result.update(epoch=f"{epoch:016x}", index=index,
                  call=dict(zip(["primitive", "index_format", "index_count", "instances", "dirty_before_flush"], call)),
                  record_sha256=hashlib.sha256(raw).hexdigest(), metadata_sha256=hashlib.sha256(metadata).hexdigest(),
                  scope="First occurrence of selected CPU pipeline state; no GPU-state readback or texture pixels")
    return result, raw[60 + size:60 + size + vs], raw[60 + size + vs:]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("record", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--inputs", type=Path, help="Correlated versioned V2GXI001/V2GXI002 input sidecar")
    parser.add_argument("--color", type=Path, help="Correlated V2GXC001 raw pre-draw color pixel sidecar")
    parser.add_argument("--after-color", type=Path, help="Correlated V2GXA001 raw post-draw color pixel sidecar (requires --color)")
    args = parser.parse_args()
    if args.after_color and not args.color:
        parser.error("--after-color requires --color")
    with args.record.open("rb") as source:
        metadata, vertex, fragment = decode(source.read(MAX_SIZE + 1))
    payloads = []
    if args.inputs:
        with args.inputs.open('rb') as source:
            metadata['inputs'], payloads = decode_inputs(source.read(MAX_INPUT_SIZE + 1), metadata)
        metadata['input_scope'] = 'CPU prefixes at first metadata occurrence; common uniforms reconstructed from current state; raw texture prefixes may be incomplete; no GPU-consumption proof'
    color_payload = None
    after_color_payload = None
    if args.color:
        with args.color.open('rb') as source:
            color_info, color_payload = decode_color(source.read(MAX_COLOR_SIZE + 1), metadata)
        metadata['color'] = color_info
    if args.after_color:
        with args.after_color.open('rb') as source:
            after_color_info, after_color_payload = decode_after_color(source.read(MAX_COLOR_SIZE + 1), metadata)
        if any(after_color_info[key] != metadata['color'][key] for key in ('width', 'height', 'pitch', 'format_id', 'gamma', 'bytes')):
            raise ValueError("Before and after color sidecar layouts disagree")
        metadata['after_color'] = after_color_info
    args.output.mkdir(parents=True, exist_ok=False)
    (args.output / "state.json").write_text(json.dumps(metadata, indent=2) + "\n")
    (args.output / "vertex-uniforms.bin").write_bytes(vertex)
    (args.output / "fragment-uniforms.bin").write_bytes(fragment)
    for entry, data in zip(metadata.get('inputs', []), payloads):
        (args.output / f"{entry['kind']}-{entry['unit']}.bin").write_bytes(data)
    if color_payload is not None:
        (args.output / "color.bin").write_bytes(color_payload)
    if after_color_payload is not None:
        (args.output / "after-color.bin").write_bytes(after_color_payload)
    print(json.dumps(metadata, indent=2))


if __name__ == "__main__":
    main()
