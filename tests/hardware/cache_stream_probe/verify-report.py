"""Verify the native opt-in stream probe; this is not a Vita guest fixture."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import statistics


def verify(raw):
    text = raw.decode('ascii')
    lines = text.splitlines()
    assert raw == ('\n'.join(lines)+'\n').encode(), 'unexpected line endings'
    assert len(lines) == 14 and lines[0] == 'cache-stream-probe-v1 pairs=12 bytes=22684'
    baseline, buffered, pairs, sizes = [], [], [], set()
    for index, line in enumerate(lines[1:-1]):
        match = re.fullmatch(r'PAIR (\d+) baseline_us=(\d+) buffered_us=(\d+) baseline_buffer=(\d+) buffered_buffer=65536 readbacks=1', line)
        assert match and int(match[1]) == index, ('pair order/results', index)
        a, b, size = map(int, match.groups()[1:])
        assert a > 0 and b > 0 and 0 < size <= 1048576, 'invalid time/buffer size'
        baseline.append(a)
        buffered.append(b)
        pairs.append(a/b)
        sizes.add(size)
    assert lines[-1] == 'PASS complete pairs=12 readbacks=24'
    a, b = statistics.median(baseline), statistics.median(buffered)
    return dict(status='PASS', pairs=12, readbacks=24, bytes_per_file=22684,
                baseline_buffers=sorted(sizes), buffered_buffer=65536,
                baseline_median_us=a, buffered_median_us=b,
                median_time_reduction_percent=round((1-b/a)*100, 2),
                median_paired_speedup=round(statistics.median(pairs), 3),
                sha256=hashlib.sha256(raw).hexdigest(),
                scope='Native open/write/close wall time; excludes readback/unlink; not shader compilation or game FPS.',
                freshness='Verify report absence before launch and native exit/title closure separately.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('report', type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.report.read_bytes()), indent=2))
