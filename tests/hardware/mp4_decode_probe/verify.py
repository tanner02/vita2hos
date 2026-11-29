"""Check report contents; hardware freshness and cleanup need separate evidence."""
from collections import Counter
import json
from pathlib import Path
import re
import sys


def verify(raw, metadata=False, legacy=False):
    metadata = metadata or legacy
    lines = raw.splitlines()
    assert lines and lines[0] == ('mp4-decode-probe-v3' if legacy else 'mp4-decode-probe-v2' if metadata else 'mp4-decode-probe-v1')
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
    if legacy:
        singleton = ['library_query','backing_alloc','backing_base','pool_open','workspace_alloc',
                     'peer_create','backing_retire','backing_hidden','pool_busy','workspace_busy','frame_busy',
                     'term_busy','peer_delete','workspace_guards','workspace_used','workspace_free','pool_close']
        expected.update({name: 1 for name in singleton})
        expected.update(frame_alloc=2,frame_guards=2,frame_free=2,peer_flush=3,peer_decode=18,peer_stop=9)
        assert all(value == 0 for tag, value in records if tag in singleton)
        for tag in ['frame_alloc','frame_guards','frame_free']:
            assert [value for name,value in records if name == tag] == [0,1]
        assert [value for tag,value in records if tag == 'peer_flush'] == [0,1,2]
        assert [value for tag,value in records if tag == 'peer_decode'] == [(m<<16)|i for m in range(3) for i in range(6)]
        assert [value for tag,value in records if tag == 'peer_stop'] == [0]*3+[1]*3+[2]*3
    total = sum(expected.values())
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
    print(json.dumps(verify(Path(sys.argv[1]).read_text(), '--metadata' in sys.argv[2:], '--legacy-memory' in sys.argv[2:]), indent=2))
