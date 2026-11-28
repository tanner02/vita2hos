"""Validate report contents only; freshness/process cleanup need separate evidence."""
from collections import Counter
import json
from pathlib import Path
import re
import sys


def verify(raw):
    lines = raw.splitlines()
    assert lines and lines[0] == 'videodec-probe-v1', 'wrong report header'
    records = []
    for line in lines[1:]:
        match = re.fullmatch(r'(PASS|FAIL) (\w+) 0x([0-9a-f]{8})', line)
        assert match and match[1] == 'PASS', line
        records.append((match[2], int(match[3], 16)))
    counts = Counter(tag for tag, _ in records)
    expected = {name: 1 for name in ['query', 'init', 'create', 'term_busy', 'available',
                                     'delete', 'stale', 'term', 'guards', 'batch_complete']}
    expected.update({name: 5 for name in ['flush', 'reject_format', 'inputs', 'drain']})
    expected['frame'] = 30
    assert counts == expected and len(records) == 60, counts
    assert records[-1] == ('batch_complete', 59)
    assert {value for tag, value in records if tag == 'frame'} == {(fmt<<16)|index for fmt in [16, 0, 1, 2, 32] for index in range(6)}
    for tag in ['flush', 'reject_format', 'inputs', 'drain']:
        assert {value for name, value in records if name == tag} == {16, 0, 1, 2, 32}
    return {'status': 'PASS', 'records': 60, 'frames': 30, 'hardware_execution': 'not established by report contents alone'}


if __name__ == '__main__':
    print(json.dumps(verify(Path(sys.argv[1]).read_text()), indent=2))
