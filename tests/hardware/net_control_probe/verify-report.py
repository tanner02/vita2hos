"""Strict owned NetCtl report verification; no console access."""
import argparse
import hashlib
import ipaddress
import json
from pathlib import Path
import re


def verify(raw):
    expected = json.loads(Path(__file__).with_name('expected-report.json').read_text())
    lines = raw.decode('ascii').splitlines()
    assert len(lines) == expected['line_count'], 'missing or extra rows'
    assert lines[0] == expected['header'], 'wrong header'
    addresses = {}
    for line, rule in zip(lines[1:], expected['order']):
        if rule['kind'] == 'literal':
            assert line == rule['text'], 'wrong progress row'
        elif rule['kind'] == 'pass':
            assert line == f"PASS {rule['tag']} 0x{rule['value']}", f"failed/malformed row: {rule['tag']}"
        else:
            match = re.fullmatch(r'IP (1[5-9]) ([0-9.]+)', line)
            assert match and int(match[1]) == rule['code'], 'wrong IPv4 row/order'
            value = ipaddress.IPv4Address(match[2])
            assert str(value) == match[2], 'noncanonical IPv4'
            addresses[rule['code']] = value
    ip = addresses[15]
    assert ip.packed[0] not in (0, 127) and ip.packed[0] < 224, 'non-unicast interface address'
    return dict(status='PASS', checks=expected['pass_count'], ip=str(ip),
                addresses={str(k): str(v) for k, v in addresses.items()},
                sha256=hashlib.sha256(raw).hexdigest(),
                freshness='Not established by report contents; verify report removal/replacement separately.',
                native_exit='Not established by report contents; verify exit status0 separately.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('report', type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.report.read_bytes()), indent=2))
