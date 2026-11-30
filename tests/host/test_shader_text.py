import hashlib
import importlib.util
from pathlib import Path
import struct

spec = importlib.util.spec_from_file_location('decoder', Path(__file__).resolve().parents[2] / 'tools/decode-shader-text.py')
decoder = importlib.util.module_from_spec(spec)
spec.loader.exec_module(decoder)
source = b'#version 430\nvoid main(){}\n'
identity = b'owned-identity'
raw = struct.pack('<8sQ8I20s20s', b'V2GXT001', 123, 7, 4, len(source),
                  0x03000000, 0x03000080, 0x03000080, 0x63000080, 1,
                  hashlib.sha1(identity).digest(), hashlib.sha1(source).digest()) + source
metadata, text = decoder.decode(raw, identity)
assert text == source and metadata['fpscr']['compiler_call_entry']['flush_to_zero']
assert metadata['fpscr']['compiler_call_entry']['default_nan'] and metadata['compiler_call_succeeded']


def changed(offset, word):
    result = bytearray(raw)
    struct.pack_into('<I', result, offset, word)
    return bytes(result)


for candidate in [raw[:-1], raw + b'x', b'BADMAGIC' + raw[8:], changed(16, 256), changed(20, 6),
                  changed(24, len(source) + 1), changed(44, 2), raw[:68] + bytes(20) + source,
                  raw[:-2] + b'x\n', raw[:88]]:
    try:
        decoder.decode(candidate, identity)
    except ValueError:
        pass
    else:
        raise AssertionError('Malformed native text accepted')
try:
    decoder.decode(raw, b'another-input')
except ValueError:
    pass
else:
    raise AssertionError('Wrong shader identity accepted')
print('PASS native GLSL integrity/correlation, FPSCR controls and 11 malformed cases')
