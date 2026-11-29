"""Verify a fresh owned UDP/TCP/P2P report; never accesses the console."""
import argparse
import hashlib
import json
from pathlib import Path
import re


def verify(path):
    expected=json.loads(Path(__file__).with_name('expected-report.json').read_text())
    data=path.read_bytes();lines=data.decode('ascii').splitlines()
    assert lines and lines[0]==expected['header'], 'wrong report header'
    rows=[]
    for line in lines[1:]:
        if line in ('WAIT udp','WAIT tcp','WAIT p2p'):
            continue
        row=re.fullmatch(r'PASS (\w+) value=([0-9a-f]{16}) errno=([0-9a-f]{8})',line)
        assert row, f'failed or malformed record: {line}'
        rows.append(row.groups())
    assert len(rows)==expected['pass_count'], 'incomplete report'
    assert [row[0] for row in rows]==expected['pass_order'], 'wrong report order'
    for name,value,error in rows:
        rule=expected['values'][name]
        if 'equal' in rule:assert value==rule['equal'], name
        if 'one_of' in rule:assert value in rule['one_of'], name
        if 'integer_range' in rule:assert rule['integer_range'][0]<=int(value,16)<=rule['integer_range'][1], name
        if 'tls_errno_equal' in rule:assert int(error,16)==rule['tls_errno_equal'], name
        if 'tls_errno_if_pending' in rule and value=='0000000080410124':
            assert int(error,16)==rule['tls_errno_if_pending'], name
    return {'status':'PASS','checks':len(rows),'sha256':hashlib.sha256(data).hexdigest()}


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('report',type=Path)
    args=parser.parse_args()
    print(json.dumps(verify(args.report),indent=2))
