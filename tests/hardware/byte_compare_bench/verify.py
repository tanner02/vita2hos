"""Validate bounded comparison benchmark evidence and summarize paired times."""
import argparse,itertools,json,statistics
from pathlib import Path
def verify(text):
    lines=text.splitlines();assert lines[0]=='byte-compare-bench-v1'
    assert len(lines)==87
    checks=lines[1].split();assert checks[0]=='correctness' and len(checks)==2 and int(checks[1],16)==272480
    rows={}
    for line in lines[2:-1]:
        p=line.split();assert p[0]=='timing' and len(p)==8
        mode,align,size,round,iterations,old,new=[int(x,16) for x in p[1:]]
        key=(mode,align,size,round);assert key not in rows and iterations==8 and old>0 and new>0
        rows[key]=(old,new)
    assert set(rows)==set(itertools.product(range(2),range(2),[4096,65536,1048576],range(7)))
    complete=lines[-1].split();assert complete[0]=='complete' and len(complete)==3 and int(complete[1],16)==0 and int(complete[2],16)==1344
    cases=[]
    for mode,align,size in itertools.product(range(2),range(2),[4096,65536,1048576]):
        pairs=[rows[(mode,align,size,r)] for r in range(7)]
        old=statistics.median(p[0] for p in pairs)/8;new=statistics.median(p[1] for p in pairs)/8
        cases.append({'memory':'cached' if mode==0 else 'uncached','offset':align,'bytes':size,'baseline_us':old,'candidate_us':new,'speedup':old/new})
    return {'status':'PASS','correctness_checks':272480,'timing_rows':84,'cases':cases,
        'limits':'Owned microbenchmark. Includes HLE baseline call overhead; does not establish renderer speedup or hardware execution by report contents alone.'}
if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('report',type=Path);a=p.parse_args();print(json.dumps(verify(a.report.read_text()),indent=2))
