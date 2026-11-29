"""Check owned draw-probe YUV report contents; native exit/freshness are separate."""
from pathlib import Path
import argparse,json,re

def verify(raw):
    lines=raw.splitlines()
    assert lines[0]=='draw_probe v16',lines[:1]
    assert not any('FAIL' in line for line in lines)
    assert [int(value,16) for value in re.findall(r'^texture_yuv_case 0x([0-9a-fA-F]{8})$',raw,re.M)]==list(range(130))
    assert lines.count('PASS texture_yuv_pixels')==130
    assert lines.count('PASS texture_yuv_profiles_and_lifetimes')==1
    assert lines[-1]=='PASS draw_probe'
    return {'status':'PASS','gpu_yuv_color_cases':130,'scope':'Report contents only; native exit and fresh report require separate evidence'}

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('report',type=Path);a=p.parse_args()
    print(json.dumps(verify(a.report.read_text()),indent=2))
