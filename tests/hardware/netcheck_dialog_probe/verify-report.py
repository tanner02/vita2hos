"""Strict owned NetCheckDialog report verification; no console access."""
import argparse
import hashlib
import json
from pathlib import Path


def verify(raw):
    expected = json.loads(Path(__file__).with_name('expected-report.json').read_text())
    rows = [expected['header']] + [f"PASS {r['tag']} 0x{r['value']}" for r in expected['order']]
    assert len(rows) == expected['line_count'], 'invalid oracle line count'
    assert len(rows)-1 == expected['pass_count'], 'invalid oracle pass count'
    assert raw == ('\n'.join(rows)+'\n').encode('ascii'), 'missing, extra, reordered, failed or malformed report row'
    return dict(status='PASS', checks=expected['pass_count'], sha256=hashlib.sha256(raw).hexdigest(),
                freshness='Not established by report contents; verify report replacement separately.',
                native_exit='Not established by report contents; verify exit status0 separately.')


def selftest():
    expected = json.loads(Path(__file__).with_name('expected-report.json').read_text())
    rows = [expected['header']] + [f"PASS {r['tag']} 0x{r['value']}" for r in expected['order']]
    good = ('\n'.join(rows)+'\n').encode('ascii')
    assert verify(good)['checks'] == expected['pass_count']
    swapped = rows.copy()
    swapped[1], swapped[2] = swapped[2], swapped[1]
    bad = [good[:-1], good+b'\n', good+b'PASS extra 0x00000000\n',
           good.replace(b'PASS', b'FAIL', 1), good.replace(b'80020411', b'00000000', 1),
           good.replace(b'netcheck-dialog-probe-v1', b'netcheck-dialog-probe-v0', 1),
           ('\n'.join(swapped)+'\n').encode('ascii'),
           ('\n'.join(rows[:-1])+'\n').encode('ascii'), good.replace(b'\n', b'\r\n'),
           good+b'\xff', good.replace(b'PASS ', b'PASS  ', 1)]
    for index, raw in enumerate(bad):
        try:
            verify(raw)
        except (AssertionError, UnicodeError):
            continue
        raise AssertionError(f'corruption accepted: {index}')
    return dict(synthetic_good='PASS', rejected_corrupt_reports=len(bad), hardware_execution='not performed')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('report', type=Path, nargs='?')
    parser.add_argument('--selftest', action='store_true')
    args = parser.parse_args()
    if args.selftest:
        result = selftest()
    else:
        parser.error('report path required unless --selftest') if args.report is None else None
        result = verify(args.report.read_bytes())
    print(json.dumps(result, indent=2))
