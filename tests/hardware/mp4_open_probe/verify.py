"""Validate report contents; require separate native/freshness/closure evidence."""
import json
from pathlib import Path
import re
import sys

TAGS = ['null_path', 'invalid_callback', 'invalid_allocator', 'fixture_write', 'default_open',
        'default_close', 'stale_handle', 'callback_open', 'callback_abi', 'callback_close', 'callback_cleanup',
        'wide_open', 'wide_callbacks', 'wide_close', 'wide_cleanup', 'reject_fragmented',
        'reject_open_rollback', 'close_failure', 'failure_cleanup', 'capacity', 'capacity_cleanup', 'guards', 'batch_complete']


def verify(raw, leak=False):
    lines = raw.splitlines()
    assert lines[0] == ('mp4-open-leak-v1' if leak else 'mp4-open-probe-v1')
    records = []
    for line in lines[1:]:
        match = re.fullmatch(r'PASS (\w+) 0x([0-9a-f]{8})', line)
        assert match, line
        records.append((match[1], int(match[2], 16)))
    expected = ['fixture_write', 'leak_open', 'leak_before_exit'] if leak else TAGS
    assert [name for name, _ in records] == expected
    values = dict(records)
    for tag in (['leak_open'] if leak else ['default_open', 'callback_open', 'wide_open', 'close_failure']):
        assert 0 < values[tag] < 0x80000000
    if leak:
        assert values['leak_before_exit'] == 1
    else:
        assert values['batch_complete'] == 22 and values['wide_callbacks'] > 0 and values['callback_abi'] > 0
        assert values['capacity'] == values['capacity_cleanup'] == 16
    return {'status': 'PASS', 'mode': 'leak' if leak else 'normal', 'records': len(records),
            'values': values, 'hardware_execution': 'not established by report contents alone'}


if __name__ == '__main__':
    print(json.dumps(verify(Path(sys.argv[1]).read_text(), '--leak' in sys.argv[2:]), indent=2))
