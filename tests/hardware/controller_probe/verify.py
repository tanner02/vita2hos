"""Verify strict controller report contents; native exit/freshness are separate evidence."""
import argparse
import json
from pathlib import Path
import re


def verify(raw):
    lines = raw.splitlines()
    assert len(lines) == 16 and lines[0] == 'controller-probe-v1', lines
    assert lines[1:4] == ['PASS default_digital 0x00000000',
                          'PASS set_analog_wide 0x00000000',
                          'PASS get_analog_wide 0x00000002']
    phases = [('cross', 'cross_seen', 0x4000, True),
              ('cross_release', 'cross_released', 0x4000, False),
              ('start', 'start_seen', 0x8, True),
              ('start_release', 'start_released', 0x8, False)]
    total, timestamp, records = 0, 0, []
    for index, (wait, passed, bit, pressed) in enumerate(phases):
        at = 4+index*2
        assert lines[at] == 'WAIT '+wait, lines[at]
        match = re.fullmatch(r'PASS '+passed+r' samples=([0-9a-f]{8}) timestamp=([0-9a-f]{16}) buttons=([0-9a-f]{8})', lines[at+1])
        assert match, lines[at+1]
        count, current, buttons = (int(field, 16) for field in match.groups())
        assert 1 <= count <= 1200 and current > timestamp
        assert bool(buttons & bit) == pressed
        total += count
        timestamp = current
        records.append({'phase': wait, 'samples': count, 'timestamp': current, 'buttons': buttons})
    assert lines[12:15] == ['PASS restore_sampling 0x00000002',
                            'PASS restored_digital 0x00000000', 'PASS cleanup 0x00000000']
    assert lines[15] == f'PASS complete passes=0000000b phases=00000004 samples={total:08x}'
    assert sum(line.startswith('PASS ') for line in lines) == 11
    return {'status': 'PASS', 'phases': records, 'samples': total, 'passes': 11,
            'native_exit_and_freshness': 'WARNING: report contents alone do not prove native exit or '
            'fresh execution; confirm report replacement and native exit status separately'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('report', type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.report.read_text()), indent=2))
