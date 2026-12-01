"""Independent sidecar extent and draw-correlation checks; no GPU execution."""
import importlib.util
from pathlib import Path
import struct

spec = importlib.util.spec_from_file_location('decoder', Path(__file__).resolve().parents[2] / 'tools/decode-draw-state.py')
decoder = importlib.util.module_from_spec(spec)
spec.loader.exec_module(decoder)
state = dict(epoch='0000000012345678', index=7, streams=[{}],
             call=dict(index_format=0, index_count=3))


def build(entries, epoch=0x12345678, index=7, version=1):
    magic = {1: b'V2GXI001', 2: b'V2GXI002'}.get(version, b'BADMAGIC')
    return struct.pack('<8sQII', magic, epoch, index, len(entries)) + b''.join(
        struct.pack('<4I', kind, unit, full, len(data)) + data for kind, unit, full, data in entries)


entries = [(1, 0, 70000, b'v' * 65536), (2, 0, 6, struct.pack('<3H', 0, 1, 2)),
           (3, 2, 36, bytes(36)), (4, 3, 20, bytes(20))]
raw = build(entries)
metadata, payloads = decoder.decode_inputs(raw, state)
assert len(metadata) == 4 and metadata[0]['truncated'] and payloads[1] == entries[1][3]
bad = [raw[:-1], raw + b'x', build(entries, epoch=1), build(entries, index=8),
       build(entries + [entries[0]]), build([(1, 1, 1, b'v')]),
       build([(2, 0, 4, bytes(4))]), build([(3, 2, 32, bytes(32))]),
       build([(4, 3, 16, bytes(16))]), build([(1, 0, 70000, b'v')]),
       build([(5, 0, 0, b'')]), build([])]
for candidate in bad:
    try:
        decoder.decode_inputs(candidate, state)
    except ValueError:
        pass
    else:
        raise AssertionError('Malformed sidecar accepted')
state['call'] = dict(index_format=0x01000000, index_count=3)
decoder.decode_inputs(build([(2, 0, 12, struct.pack('<3I', 0, 70000, 2))]), state)
state['textures'] = [dict(slot=15, layout=[0, 1, 2, 2, 2, 1, 1024, 2048, 2097152, 1])]
metadata, payloads = decoder.decode_inputs(build([(5, 15, 2097152, bytes(65536))]), state)
assert metadata[0]['truncated'] and metadata[0]['kind'] == 'texture-source'
for candidate in [build([(5, 14, 2097152, bytes(65536))]),
                  build([(5, 15, 65536, bytes(65536))]),
                  build([(5, 32, 2097152, bytes(65536))])]:
    try:
        decoder.decode_inputs(candidate, state)
    except ValueError:
        pass
    else:
        raise AssertionError('Invalid texture descriptor correlation accepted')

# V2 increases only texture prefixes; legacy V1 keeps the original 64 KiB cap.
state['textures'] = [dict(slot=4, layout=[0, 63, 2, 3, 4, 5, 256, 256, 87408, 9])]
metadata, payloads = decoder.decode_inputs(
    build([(5, 4, 87408, bytes(87408))], version=2), state)
assert metadata[0]['sidecar_version'] == 2 and metadata[0]['saved'] == 87408
for full, stored, truncated in [(131072, 131072, False), (131073, 131072, True)]:
    state['textures'][0]['layout'][8] = full
    metadata, payloads = decoder.decode_inputs(
        build([(5, 4, full, bytes(stored))], version=2), state)
    assert metadata[0]['saved'] == stored and metadata[0]['truncated'] is truncated
metadata, payloads = decoder.decode_inputs(
    build([(1, 0, 70000, b'v' * 65536), (5, 4, 131073, b't' * 131072)], version=2), state)
assert metadata[0]['saved'] == 65536 and metadata[0]['truncated']
assert metadata[1]['saved'] == 131072 and metadata[1]['truncated']
state['textures'][0]['layout'][8] = 87408
for candidate in [build([(5, 4, 87408, bytes(65536))], version=2),
                  build([(1, 0, 70000, b'v' * 65537)], version=2),
                  build([(5, 4, 131073, bytes(131073))], version=2),
                  build([(5, 4, 87408, bytes(87408))], version=3)]:
    try:
        decoder.decode_inputs(candidate, state)
    except ValueError:
        pass
    else:
        raise AssertionError('Invalid versioned prefix accepted')
print('PASS legacy/V2 prefixes, U16/U32 requests, correlation and malformed sidecars')
