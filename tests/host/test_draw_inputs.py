"""Independent sidecar extent and draw-correlation checks; no GPU execution."""
import importlib.util
from pathlib import Path
import struct

spec = importlib.util.spec_from_file_location('decoder', Path(__file__).resolve().parents[2] / 'tools/decode-draw-state.py')
decoder = importlib.util.module_from_spec(spec)
spec.loader.exec_module(decoder)
state = dict(epoch='0000000012345678', index=7, streams=[{}],
             call=dict(index_format=0, index_count=3))


def build(entries, epoch=0x12345678, index=7):
    return struct.pack('<8sQII', b'V2GXI001', epoch, index, len(entries)) + b''.join(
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
print('PASS input prefixes, U16/U32 requests, correlation and 12 malformed sidecars')
