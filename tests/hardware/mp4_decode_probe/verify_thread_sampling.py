"""Validate an owned known-PC capture; deployment freshness needs separate proof."""
import argparse,json,re
from pathlib import Path
from verify import verify
def verify_sampling(report,media,fixture,manifest):
    result=verify(report,True)
    match=re.fullmatch(r'thread-probe-fixture-v1\nspin_pc 0x([0-9a-f]{8})\n',fixture)
    assert match
    begin=int(match[1],16)&~1;size=manifest['thread_sampling']['chunk_bytes']
    assert begin and 0<size<=64
    rows=[]
    for line in media.splitlines():
        if not line.startswith('THREAD_CONTEXT_SAMPLE '):continue
        fields=dict(re.findall(r'(\w+)=(0x[0-9a-f]+|-?\d+)',line))
        required={'uid','index','lookup','pause','read','resume','paused','resumed','guards','isa32','pc','sp','lr','fp','psr'}
        assert set(fields)==required and len(line.split())==len(required)+1
        rows.append({k:int(v,0) for k,v in fields.items()})
    assert len(rows)==3 and [r['index'] for r in rows]==[0,1,2]
    assert len({r['uid'] for r in rows})==1 and rows[0]['uid']>0
    for r in rows:
        assert all(r[k]==0 for k in ['lookup','pause','read','resume'])
        assert all(r[k]==1 for k in ['paused','resumed','guards','isa32'])
    known=[r for r in rows if begin<=r['pc']<begin+size]
    assert known and all(0<r['sp']<=0xffffffff and 0<r['lr']<=0xffffffff for r in known)
    result.update(context_samples=3,known_pc_samples=len(known),known_pc_begin=begin,known_pc_bytes=size,
        native_context_guards=True,resume_results_zero=True,
        limitation='Report validation proves internal evidence consistency; fresh staging, actual native execution and title closure must be established separately.')
    return result
if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for name in ['report','media','fixture','manifest']:p.add_argument(name,type=Path)
    a=p.parse_args();print(json.dumps(verify_sampling(a.report.read_text(),a.media.read_text(),a.fixture.read_text(),json.loads(a.manifest.read_text())),indent=2))
