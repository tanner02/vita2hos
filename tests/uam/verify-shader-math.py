"""Validate native packed-half GPU results against a separate IEEE half oracle."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct

INPUTS = [0x00003c00, 0x3c000000, 0x38003400, 0x00003400,
          0x3c003c00, 0x80003c00, 0, 0x3c003800]


def result_words(mode, word):
    red, green = struct.unpack('<ee', struct.pack('<I', word))
    if mode == 2:
        # Round through half precision independently of the fixture's integer table.
        red, green = struct.unpack('<ee', struct.pack('<ee', red * .5 + .25, green * .25 + .5))
    channels = [red, green, 1 if mode == 1 else 0, 0 if mode == 1 else 1]
    return struct.unpack('<4I', struct.pack('<4f', *channels))


def verify(raw):
    if len(raw) > 16384 or b'\r' in raw or not raw.endswith(b'\n'):
        raise ValueError('Invalid report extent or encoding')
    lines = raw.decode('ascii')[:-1].split('\n')
    header = re.fullmatch(r'shader-math-probe-v1 modes=3 pixels=24 baselines=2 opt=([0-3])', lines[0] if lines else '')
    if len(lines) != 38 or not header:
        raise ValueError('Wrong header or record count')
    fp = re.fullmatch(r'FP original=([0-9a-f]{8}) restored=([0-9a-f]{8}) compile_fz=0 compile_round=nearest', lines[1])
    if not fp or fp[1] != fp[2]:
        raise ValueError('Compile environment was not restored')
    memory = re.fullmatch(r'MEM input=([0-9a-f]{16}) result=([0-9a-f]{16})', lines[2])
    if not memory or int(memory[2],16) != int(memory[1],16)+512:
        raise ValueError('Invalid readback buffer offsets')
    row = 3
    for baseline in range(2):
        if lines[row:row+2] != [f'BEGIN pass={baseline}', f'BASELINE pass={baseline} pixels=8 rgba=ffff00ff guards=1']:
            raise ValueError('Missing clear/draw baseline')
        row += 2
    for mode in range(3):
        if lines[row] != f'BEGIN pass={mode+2}':
            raise ValueError('Wrong GPU pass order')
        row += 1
        for index, word in enumerate(INPUTS):
            wanted = ','.join(f'{value:08x}' for value in result_words(mode, word))
            expected = f'VALUE mode={mode} index={index} packed={word:08x} grid=ff00ff00 expected={wanted} actual={wanted}'
            if lines[row] != expected:
                raise ValueError(f'GPU result differs from half oracle at mode {mode}, pixel {index}')
            row += 1
        if lines[row] != f'GUARDS mode={mode} pass=1':
            raise ValueError('Missing or failed buffer guards')
        row += 1
    if lines[row] != 'PASS complete modes=3 pixels=24 guards=3 baselines=2':
        raise ValueError('Incomplete GPU probe')
    return dict(status='PASS', modes=3, optimization=int(header[1]), result_vectors=24, component_samples=96, guards=3, baseline_samples=16,
                compile_fpscr_restored=True, report_sha256=hashlib.sha256(raw).hexdigest(),
                scope='Owned native GLSL half-carrier operations; no Vita shader equivalence or game rendering claim')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('report', type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.report.read_bytes()), indent=2))
