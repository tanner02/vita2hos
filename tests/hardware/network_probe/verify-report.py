"""Check a freshly retrieved owned networking report; does not access hardware."""
import argparse
import hashlib
import json
from pathlib import Path
import re


def verify(path):
    expected=json.loads((Path(__file__).with_name('expected-report.json')).read_text())
    data=path.read_bytes()
    lines=data.decode('ascii').splitlines()
    assert lines and lines[0]==expected['header'], 'wrong report header'
    rows=[]
    for line in lines[1:]:
        if line in ('WAIT udp','WAIT tcp'):
            continue
        match=re.fullmatch(r'PASS (\w+) value=([0-9a-f]{16}) errno=([0-9a-f]{8})',line)
        assert match, f'failed or malformed record: {line}'
        rows.append(match.groups())
    assert len(rows)==expected['pass_count'], 'incomplete report'
    assert [row[0] for row in rows]==expected['pass_order'], 'unexpected report order'
    values={name:value for name,value,_ in rows}
    errnos={name:error for name,_,error in rows}
    for name,value in expected['values'].items():
        assert values[name] in (value if isinstance(value,list) else [value]), name
    assert errnos['nbio_empty_return']=='00000023'
    assert errnos['nbio_positive_errno']=='00000023'
    if values['tcp_connect_started']=='0000000080410124':
        assert errnos['tcp_connect_started']=='00000024'
    return {'status':'PASS','checks':len(rows),'sha256':hashlib.sha256(data).hexdigest()}


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('report',type=Path)
    args=parser.parse_args()
    print(json.dumps(verify(args.report),indent=2))
