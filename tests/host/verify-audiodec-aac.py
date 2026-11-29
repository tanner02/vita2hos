"""Verify real AAC PCM through the shared Vita audio provider and owned pools."""
import argparse
import importlib.util
import json
from pathlib import Path
import subprocess


def run(args):
    repo=Path(__file__).resolve().parents[2]
    out=args.output.resolve();out.mkdir(parents=True,exist_ok=True)
    spec=importlib.util.spec_from_file_location('aac_backend',Path(__file__).with_name('verify-aac-decoder.py'))
    backend=importlib.util.module_from_spec(spec);spec.loader.exec_module(backend)
    backend.run(argparse.Namespace(ffmpeg_source=args.ffmpeg_source,ffmpeg_build=args.ffmpeg_build,output=out/'backend'))
    atrac=repo/'external/Vita3K/external/LibAtrac9/C/src';prepared=out/'atrac9'
    subprocess.run(['python3',str(repo/'tools/prepare-atrac9.py'),'--source',str(atrac),'--output',str(prepared)],check=True)
    objects=[]
    for source in sorted(atrac.glob('*.c')):
        compiled=prepared/source.name if source.name in ['utility.c','bit_reader.c','bit_allocation.c','unpack.c'] else source
        obj=out/('atrac9-'+source.stem+'.o');objects.append(obj)
        subprocess.run(['cc','-std=c99','-O2','-fsanitize=address,undefined','-fno-sanitize-recover=all',
                        '-I'+str(atrac),'-c',str(compiled),'-o',str(obj)],check=True)
    archive=out/'libvita_atrac9.a';subprocess.run(['ar','rcs',str(archive),*[str(p) for p in objects]],check=True)
    binary=out/'audiodec-aac-host'
    flags=['cc','-std=gnu11','-O2','-g','-Wall','-Wextra','-Werror','-Wno-unused-parameter','-no-pie','-fno-short-enums',
           '-DTEST_THREADED_MUTEX','-DVITA2HOS_HAS_AAC_DECODER=1','-fsanitize=address,undefined','-fno-sanitize-recover=all',
           *['-I'+str(p) for p in [repo/'tests/host/stubs',repo/'include',repo/'external/mlib',repo/'external/vita-headers/include',
                                 atrac,args.ffmpeg_build,args.ffmpeg_source]]]
    libraries=[str(archive),str(args.ffmpeg_build/'libavcodec/libavcodec.a'),str(args.ffmpeg_build/'libavutil/libavutil.a'),'-lm','-pthread']
    bridge=[str(repo/'source/aac_decoder.c'),str(repo/'source/avc_decoder_lock.c')]
    subprocess.run([*flags,str(repo/'tests/host/audiodec_aac.c'),*bridge,*libraries,'-o',str(binary)],check=True)
    # Preserve the existing AT9 decode and failure corpus with AAC compiled in.
    at9=out/'audiodec-at9-with-aac'
    subprocess.run([*flags,str(repo/'tests/host/audiodec.c'),*bridge,*libraries,'-o',str(at9)],check=True)
    subprocess.run([str(at9)],check=True)
    cases=[]
    for fixture in sorted((out/'backend').glob('*.bin')):
        pcm=out/(fixture.stem+'.s16')
        subprocess.run([str(binary),str(fixture),str(pcm)],check=True)
        actual=pcm.read_bytes();reference=fixture.with_suffix('.s16').read_bytes();assert actual==reference,fixture.name
        cases.append({'fixture':fixture.name,'pcm_bytes':len(actual),'backend_pcm':'exact',
                      'pool_lifetime':'backing UID removed during decode; mapping released after final pool close'})
    # Run the hardware guest's actual source against these providers, without
    # requiring the Vita SDK. Native import transport is checked by its builder.
    probe=repo/'tests/hardware/audiodec_aac_probe'
    spec=importlib.util.spec_from_file_location('aac_probe_builder',probe/'build.py')
    builder=importlib.util.module_from_spec(spec);spec.loader.exec_module(builder)
    guest=out/'probe';guest.mkdir(exist_ok=True)
    manifest={'fixture':builder.prepare(out/'backend',guest)}
    adapter=guest/'source-model'
    subprocess.run([*flags,'-I'+str(guest),str(repo/'tests/host/audiodec_aac_probe.c'),
                    *bridge,*libraries,'-o',str(adapter)],check=True)
    report=guest/'host-report.txt';subprocess.run([str(adapter),str(report)],check=True)
    spec=importlib.util.spec_from_file_location('aac_probe_verifier',probe/'verify.py')
    verifier=importlib.util.module_from_spec(spec);spec.loader.exec_module(verifier)
    raw=report.read_text();probe_result=verifier.verify(raw,manifest)
    lines=raw.splitlines()
    corruptions=[lines[:-1],lines+[lines[1]],
                 [line.replace('PASS query','FAIL query') for line in lines],
                 [line.replace('PASS query 0x00000000','PASS query 0x00000008') for line in lines],
                 [line.replace('PASS pcm_error 0x00000001','PASS pcm_error 0x00000003') for line in lines],
                 lines[:-1]+['PASS batch_complete 0x00000000']]
    for corrupt in corruptions:
        try:verifier.verify('\n'.join(corrupt),manifest)
        except AssertionError:pass
        else:raise AssertionError('Corrupted probe report was accepted')
    result={'status':'PASS','cases':cases,'at9_regression_with_aac':'PASS',
            'owned_probe_source_model':probe_result,'corrupt_reports_rejected':len(corruptions),
            'scope':'Owned host Vita provider models; native ARM32 guest ABI and Switch execution still require owned hardware evidence'}
    (out/'verification.json').write_text(json.dumps(result,indent=2)+'\n');print(json.dumps(result,indent=2))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--ffmpeg-source',type=Path,required=True)
    p.add_argument('--ffmpeg-build',type=Path,required=True)
    p.add_argument('--output',type=Path,required=True)
    run(p.parse_args())
