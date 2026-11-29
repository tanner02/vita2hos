"""Validate the startup-only native DKSH output comparison report."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import statistics


def verify(data):
    if len(data) > 16384 or not data.endswith(b'\n'):
        raise ValueError('Invalid report extent')
    lines = data.decode('ascii').splitlines()
    if len(lines) != 14 or lines[0] != 'uam-output-probe-v1 pairs=6 limit=8388608':
        raise ValueError('Invalid report header or row count')
    if lines[-1] != 'PASS complete pairs=6 byte_matches=6 refused_short=6 cleanup=1':
        raise ValueError('Incomplete native comparison')
    epoch = None
    pairs = []
    for index, stage in enumerate([0, 4, 4, 0, 4, 4]):
        file = re.fullmatch(r'FILE (\d+) /vita2hos/\.uam-output-probe-([0-9a-f]{16})-(\d+)\.dksh', lines[1 + 2 * index])
        pair = re.fullmatch(r'PAIR (\d+) stage=(\d+) bytes=(\d+) compile_us=(\d+) memory_us=(\d+) file_us=(\d+) guards=1 cleanup=1', lines[2 + 2 * index])
        if not file or not pair:
            raise ValueError('Invalid file or pair row')
        if int(file[1]) != index or int(file[3]) != index:
            raise ValueError('File index mismatch')
        if epoch is None:
            epoch = file[2]
        if file[2] != epoch:
            raise ValueError('Mixed probe runs')
        values = [int(value) for value in pair.groups()]
        number, observed_stage, size, compile_us, memory_us, file_us = values
        if number != index or observed_stage != stage:
            raise ValueError('Pair identity mismatch')
        if size < 512 or size > 8388608 or size % 256 or not compile_us:
            raise ValueError('Invalid output size or compile time')
        pairs.append(dict(index=index, stage=stage, bytes=size, compile_us=compile_us,
                          memory_us=memory_us, file_us=file_us))
    if [p['bytes'] for p in pairs[:3]] != [p['bytes'] for p in pairs[3:]]:
        raise ValueError('Repeated shader output size mismatch')
    return dict(status='PASS', pairs=pairs, report_sha256=hashlib.sha256(data).hexdigest(),
                median_memory_us=statistics.median(p['memory_us'] for p in pairs),
                median_file_us=statistics.median(p['file_us'] for p in pairs),
                scope='Emission comparison; file includes create/write/read/unlink. No FPS claim.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('report', type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.report.read_bytes()), indent=2))
