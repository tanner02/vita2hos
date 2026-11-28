"""Reuse the original structural fixture and create a sparse >4-GiB view."""
from pathlib import Path
import hashlib
import json
import runpy
import struct
import sys


def generate(output):
    output = Path(output)
    script = Path(__file__).resolve().parents[2]/'host/mp4_session_fixture.py'
    old = sys.argv
    try:
        sys.argv = [str(script), str(output/'base_fixture.h')]
        scope = runpy.run_path(str(script))
    finally:
        sys.argv = old
    normal, fragmented = scope['data'], scope['fragmented']
    base = 1 << 32
    def rewrite(raw):
        position, result = 0, bytearray()
        while position < len(raw):
            size = int.from_bytes(raw[position:position+4], 'big')
            name = raw[position+4:position+8]
            assert size >= 8 and position+size <= len(raw)
            data = raw[position+8:position+size]
            if name in [b'moov', b'trak', b'mdia', b'minf', b'stbl']:
                data = rewrite(data)
            if name == b'stco':
                assert data[:8] == b'\0\0\0\0\0\0\0\1'
                offset = int.from_bytes(data[8:], 'big')
                name, data = b'co64', data[:8]+struct.pack('>Q', base+offset+4)
            result += struct.pack('>I', len(data)+8)+name+data
            position += size
        return bytes(result)
    sparse = rewrite(normal)
    assert len(sparse) == len(normal)+4
    prefix = struct.pack('>I4sQ', 1, b'free', base)
    text = '/* Original structural samples; not playable codec media. */\n'
    for name, raw in [('owned_fixture', normal), ('fragment_fixture', fragmented),
                      ('sparse_fixture', sparse), ('sparse_prefix', prefix)]:
        text += f'static const unsigned char {name}[]={{'+','.join(str(x) for x in raw)+'};\n'
    (output/'owned_fixture.h').write_text(text)
    (output/'owned-fixture.bin').write_bytes(normal)
    manifest = {'origin': 'Original structural raw-sample MP4, no game media',
                'normal_sha256': hashlib.sha256(normal).hexdigest(),
                'fragmented_sha256': hashlib.sha256(fragmented).hexdigest(),
                'sparse_view_sha256': hashlib.sha256(prefix+sparse).hexdigest(),
                'sparse_base': base, 'sparse_size': base+len(sparse),
                'limits': 'Sparse view is callback-generated; no 4-GiB file is allocated'}
    (output/'fixture.json').write_text(json.dumps(manifest, indent=2)+'\n')
    return manifest
