"""Check exact owned mutex report order/values; no console access."""
import argparse
import hashlib
import json
from pathlib import Path
import re


def verify(raw, variant):
    expected = json.loads(Path(__file__).with_name('expected-report.json').read_text())
    spec = expected['variants'][variant]
    lines = raw.decode('ascii').splitlines()
    assert len(lines) == spec['line_count'], 'missing or extra report rows'
    assert lines[0] == expected['header'], 'wrong report header'
    assert lines[1] == f"VARIANT {variant} sdk={spec['compiled_sdk']}", 'wrong variant/SDK'
    rows = []
    for line in lines[2:]:
        match = re.fullmatch(r'PASS (\w+) 0x([0-9a-f]{8})', line)
        assert match, f'failed or malformed row: {line}'
        rows.append(match.groups())
    assert [name for name, _ in rows] == spec['pass_order'], 'wrong PASS order'
    for name, value in rows:
        rule = spec['values'][name]
        if 'equal' in rule:
            assert value == rule['equal'], name
        if 'one_of' in rule:
            assert value in rule['one_of'], name
        if 'integer_range' in rule:
            assert rule['integer_range'][0] <= int(value, 16) <= rule['integer_range'][1], name
    values = dict(rows)
    for group in spec['distinct_uid_groups']:
        assert len({values[name] for name in group}) == len(group), 'aliased UID values'
    return dict(status='PASS', variant=variant, compiled_sdk=spec['compiled_sdk'], checks=len(rows),
                sha256=hashlib.sha256(raw).hexdigest(),
                freshness='Not established by report contents; verify old report removal/replacement separately.',
                native_exit='Not established by report contents; verify exit status 0 separately.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('report', type=Path)
    parser.add_argument('--variant', choices=['legacy', 'modern'], required=True)
    args = parser.parse_args()
    print(json.dumps(verify(args.report.read_bytes(), args.variant), indent=2))
