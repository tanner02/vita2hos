"""Check report contents; hardware freshness and cleanup need separate evidence."""
from collections import Counter
import json
from pathlib import Path
import re
import sys


def verify(raw, metadata=False):
    lines = raw.splitlines()
    assert lines and lines[0] == ('mp4-decode-probe-v2' if metadata else 'mp4-decode-probe-v1')
    records = []
    for line in lines[1:]:
        match = re.fullmatch(r'(PASS|FAIL) (\w+) 0x([0-9a-f]{8})', line)
        assert match and match[1] == 'PASS', line
        records.append((match[2], int(match[3], 16)))
    expected = {name: 1 for name in ['open', 'start', 'enable', 'query', 'init', 'create',
                                    'reference_next', 'reference_previous', 'reference_copy',
                                    'reference_preserved', 'reader_stop', 'delete', 'term',
                                    'close', 'cleanup', 'batch_complete']}
    expected.update({name: 3 for name in ['position', 'flush', 'eof', 'frames', 'reader']})
    expected.update({name: 18 for name in ['unit', 'copy', 'decode', 'frame']})
    expected.update(stop=9, drain_bound=9)
    if metadata:
        expected.update(metadata_compact=1, metadata_named=1)
        assert [value for tag, value in records if tag.startswith('metadata_')] == [0, 0]
    total = 123 if metadata else 121
    assert Counter(tag for tag, _ in records) == expected and len(records) == total
    assert records[-1] == ('batch_complete', total-1)
    for tag in ['unit', 'copy', 'decode', 'frame']:
        assert [value for name, value in records if name == tag] == [(mode << 16) | i for mode in range(3) for i in range(6)]
    for tag in ['position', 'flush', 'eof', 'frames', 'reader']:
        assert [value for name, value in records if name == tag] == [0, 1, 2]
    for tag in ['stop', 'drain_bound']:
        assert [value for name, value in records if name == tag] == [0]*3+[1]*3+[2]*3
    return {'status': 'PASS', 'records': len(records), 'decoded_frames': 18,
            'modes': ['cached reset', 'direct reset', 'resumed seek and references'],
            'hardware_execution': 'not established by report contents alone'}


if __name__ == '__main__':
    print(json.dumps(verify(Path(sys.argv[1]).read_text(), '--metadata' in sys.argv[2:]), indent=2))
