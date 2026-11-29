"""Validate AAC probe contents; freshness and native process exit are separate evidence."""
from collections import Counter
import argparse
import json
from pathlib import Path
import re


def verify(raw,manifest):
    lines=raw.splitlines();assert lines[0]=='audiodec-aac-probe-v1'
    records=[]
    for line in lines[1:]:
        match=re.fullmatch(r'(PASS|FAIL) (\w+) 0x([0-9a-f]{8})',line);assert match and match[1]=='PASS',line
        records.append((match[2],int(match[3],16)))
    cases=manifest['fixture']['cases'];assert len(cases)==8
    per_case=['query','backing_alloc','backing_base','pool_open','workspace_alloc','external_create','at9_init','aac_init',
              'create','term_busy','backing_retire','backing_hidden','workspace_busy','pool_busy','delete','aac_term','at9_term',
              'external_after_term','internal_error','pcm_error','external_delete','workspace_guards','workspace_free','pool_close','case_done']
    expected={tag:8 for tag in per_case};frames=sum(c['frames'] for c in cases)
    expected.update({tag:frames for tag in ['decode','frame','peer']});expected['batch_complete']=1
    assert Counter(tag for tag,_ in records)==expected and len(records)==sum(expected.values())
    assert records[-1]==('batch_complete',len(records)-1)
    for tag in per_case:
        values=[value for name,value in records if name==tag]
        if tag=='pcm_error':assert [v>>16 for v in values]==list(range(8)) and all((v&65535)<=2 for v in values)
        else:assert values==list(range(8)),tag
    wanted=[(case<<16)|i for case,c in enumerate(cases) for i in range(c['frames'])]
    for tag in ['decode','frame','peer']:assert [value for name,value in records if name==tag]==wanted,tag
    return {'status':'PASS','checks':len(records),'primary_frames':frames,'external_frames':frames+8,
            'max_pcm_error_per_case':[v&65535 for tag,v in records if tag=='pcm_error'],
            'hardware_execution':'not established by report contents alone'}


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('report',type=Path);p.add_argument('--manifest',type=Path,required=True)
    a=p.parse_args();print(json.dumps(verify(a.report.read_text(),json.loads(a.manifest.read_text())),indent=2))
