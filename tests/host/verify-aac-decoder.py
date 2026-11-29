"""Generate owned AAC-LC samples and compare the isolated bridge with FFmpeg PCM."""
import argparse
import array
import hashlib
import json
from pathlib import Path
import struct
import subprocess


def run(args):
    repo=Path(__file__).resolve().parents[2]
    assert (args.ffmpeg_source/'RELEASE').read_text().strip()=='8.0.1'
    out=args.output.resolve();out.mkdir(parents=True,exist_ok=True)
    binary=out/'aac-decoder-host'
    subprocess.run(['cc','-std=gnu11','-O2','-g','-Wall','-Wextra','-Werror','-fno-short-enums',
                    '-DTEST_THREADED_MUTEX','-fsanitize=address,undefined','-fno-sanitize-recover=all',
                    '-I'+str(repo/'include'),'-I'+str(repo/'tests/host/stubs'),
                    '-I'+str(args.ffmpeg_build),'-I'+str(args.ffmpeg_source),
                    str(repo/'tests/host/aac_decoder.c'),str(repo/'source/aac_decoder.c'),str(repo/'source/avc_decoder_lock.c'),
                    str(args.ffmpeg_build/'libavcodec/libavcodec.a'),str(args.ffmpeg_build/'libavutil/libavutil.a'),
                    '-o',str(binary),'-lm','-pthread'],check=True)
    cases=[]
    for rate in [44100,48000]:
        for channels in [1,2]:
            prefix=out/f'owned-{rate}-{channels}'
            adts=prefix.with_suffix('.aac');reference=prefix.with_suffix('.s16')
            expression='0.4*sin(2*PI*997*t)'+('|0.25*cos(2*PI*1301*t)' if channels==2 else '')
            subprocess.run(['ffmpeg','-hide_banner','-loglevel','error','-y','-f','lavfi','-i',
                            f'aevalsrc={expression}:s={rate}:d=0.18','-c:a','aac','-profile:a','aac_low',
                            '-b:a',str(64000*channels),'-f','adts',str(adts)],check=True)
            subprocess.run(['ffmpeg','-hide_banner','-loglevel','error','-y','-i',str(adts),
                            '-c:a','pcm_s16le','-f','s16le',str(reference)],check=True)
            data=adts.read_bytes();packets=[];raw=[];offset=0
            while offset<len(data):
                h=data[offset:offset+7];assert len(h)==7 and h[0]==255 and h[1]&0xf6==0xf0
                assert (h[2]>>6)+1==2 and h[6]&3==0
                length=((h[3]&3)<<11)|(h[4]<<3)|(h[5]>>5);header=7 if h[1]&1 else 9
                packet=data[offset:offset+length];assert len(packet)==length and length>=header
                packets.append(packet);raw.append(packet[header:]);offset+=length
            assert offset==len(data)
            expected=array.array('h',reference.read_bytes());assert len(expected)==len(packets)*1024*channels
            for mode,units in [('adts',packets),('raw',raw)]:
                fixture=out/(prefix.name+'-'+mode+'.bin');pcm=fixture.with_suffix('.s16')
                fixture.write_bytes(struct.pack('<5I',0x31434141,rate,channels,mode=='adts',len(units))+
                                    b''.join(struct.pack('<I',len(unit))+unit for unit in units))
                subprocess.run([str(binary),str(fixture),str(pcm)],check=True)
                actual=array.array('h',pcm.read_bytes());assert len(actual)==len(expected)
                delta=max(abs(a-b) for a,b in zip(actual,expected));assert delta<=2,(fixture.name,delta)
                cases.append({'sample_rate':rate,'channels':channels,'mode':mode,'frames':len(units),
                              'pcm_samples_per_channel':len(packets)*1024,'max_pcm_error':delta,
                              'fixture_sha256':hashlib.sha256(fixture.read_bytes()).hexdigest()})
    result={'status':'PASS','cases':cases,'binary_sha256':hashlib.sha256(binary.read_bytes()).hexdigest(),
            'reference_ffmpeg':subprocess.check_output(['ffmpeg','-version'],text=True).splitlines()[0],
            'scope':'Owned host fixtures, mono/stereo AAC-LC raw and ADTS; native Vita ABI and Switch execution not established',
            'unsupported':'SBR/HE-AAC configuration remains explicitly unsupported'}
    (out/'verification.json').write_text(json.dumps(result,indent=2)+'\n');print(json.dumps(result,indent=2))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--ffmpeg-source',type=Path,required=True)
    p.add_argument('--ffmpeg-build',type=Path,required=True)
    p.add_argument('--output',type=Path,required=True)
    run(p.parse_args())
