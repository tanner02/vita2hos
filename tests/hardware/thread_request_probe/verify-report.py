"""Validate the complete owned fixture report and optionally its native samples.

Fresh execution, launch identity and epoch freshness require separate evidence.
"""
import argparse
import json
from pathlib import Path
import re


def verify_report(text):
    lines = text.splitlines()
    assert len(lines) == 16 and lines[0] == 'thread-request-fixture-v1', 'header/line count'
    workers = {}
    for index, name in [(5, 'one'), (6, 'two')]:
        m = re.fullmatch(r'WORKER '+name+r' uid=0x([0-9a-f]{8}) spin=0x([0-9a-f]{8})', lines[index])
        assert m, ('metadata', name)
        uid, spin = (int(x, 16) for x in m.groups())
        assert 0 < uid <= 0x7fffffff and 0 < spin <= 0xfffffffc and spin % 4 == 0, ('uid/address', name)
        workers[name] = dict(uid=uid, spin=spin)
    assert workers['one']['uid'] != workers['two']['uid'], 'duplicate UID'
    assert workers['one']['spin'] != workers['two']['spin'], 'duplicate spin pointer'
    expected = [(1, 'create_one', workers['one']['uid']), (2, 'start_one', 0),
                (3, 'create_two', workers['two']['uid']), (4, 'start_two', 0),
                (7, 'sampling_window', 0), (8, 'wait_one', 0), (9, 'wait_two', 0),
                (10, 'delete_one', 0), (11, 'delete_two', 0),
                (14, 'cleanup', 0), (15, 'complete', 0)]
    for index, tag, value in expected:
        assert lines[index] == f'PASS {tag} 0x{value:08x}', (index, tag)
    for index, name in [(12, 'one'), (13, 'two')]:
        m = re.fullmatch(r'PASS progress_'+name+r' 0x([0-9a-f]{8})', lines[index])
        assert m and int(m[1], 16) > 0, ('progress', name)
    return workers


SAMPLE = re.compile(
    r'THREAD_CONTEXT_SAMPLE epoch=([0-9a-f]{16}) sequence=([0-9a-f]{16})'
    r' uid=0x([0-9a-f]{8}) index=([0-2]) lookup=0 pause=0x00000000'
    r' read=0x00000000 resume=0x00000000 paused=1 resumed=1 guards=1 isa32=1'
    r' pc=0x([0-9a-f]{16}) sp=0x([0-9a-f]{16}) lr=0x([0-9a-f]{16})'
    r' fp=0x([0-9a-f]{16}) psr=0x([0-9a-f]{8})')


def verify_samples(text, workers, manifest):
    lines = text.splitlines()
    assert len(lines) == 7, 'expected header plus exactly six native samples'
    header = re.fullmatch(r'thread-probe-v2 epoch=([0-9a-f]{16})', lines[0])
    assert header and int(header[1], 16) > 0, 'native header epoch'
    epoch = header[1]
    sizes = {}
    for name in ['one', 'two']:
        symbol = manifest['spin_symbols']['spin_'+name]
        size = symbol['size']
        assert type(size) is int and size > 0, ('symbol size', name)
        assert workers[name]['spin'] + size <= 0x100000000, 'range overflow'
        sizes[name] = size
    a, b = workers['one']['spin'], workers['two']['spin']
    assert a + sizes['one'] <= b or b + sizes['two'] <= a, 'overlapping dynamic spin ranges'
    for row, line in enumerate(lines[1:]):
        m = SAMPLE.fullmatch(line)
        assert m, ('native sample format/results', row)
        captured_epoch, seq, uid, index, pc, sp, lr, fp, psr = m.groups()
        sequence, index, pc = int(seq, 16), int(index), int(pc, 16)
        assert captured_epoch == epoch, 'epoch disagreement'
        assert sequence == row // 3 + 1 and index == row % 3, 'request sequence/sample index'
        name = 'one' if sequence == 1 else 'two'
        assert int(uid, 16) == workers[name]['uid'], ('sample UID', name)
        assert workers[name]['spin'] <= pc < workers[name]['spin'] + sizes[name], ('PC outside dynamic spin range', name, hex(pc))
    return epoch


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('report', type=Path)
    parser.add_argument('--samples', type=Path, help='native thread-probe.txt (optional)')
    parser.add_argument('--manifest', type=Path, help='required with --samples')
    args = parser.parse_args()
    if args.samples and not args.manifest:
        parser.error('--samples requires --manifest')
    workers = verify_report(args.report.read_text())
    result = dict(fixture='PASS', workers=workers, freshness='requires separate evidence')
    if args.samples:
        result['epoch'] = verify_samples(args.samples.read_text(), workers, json.loads(args.manifest.read_text()))
        result['sampler'] = 'PASS'
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
