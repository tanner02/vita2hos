"""Build an owned AAC ABI probe from hash-checked generated host fixtures; never deploy."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import struct
import subprocess

EXPECTED={'sceAudiodecGetContextSize','sceAudiodecCreateDecoderExternal','sceAudiodecInitLibrary',
          'sceAudiodecTermLibrary','sceAudiodecCreateDecoder','sceAudiodecDecode','sceAudiodecDecodeNFrames',
          'sceAudiodecDeleteDecoder','sceAudiodecClearContext','sceAudiodecDeleteDecoderExternal','sceAudiodecGetInternalError',
          'sceKernelAllocMemBlock','sceKernelGetMemBlockBase','sceKernelFreeMemBlock',
          'sceCodecEngineOpenUnmapMemBlock','sceCodecEngineAllocMemoryFromUnmapMemBlock',
          'sceCodecEngineFreeMemoryFromUnmapMemBlock','sceCodecEngineCloseUnmapMemBlock',
          'sceIoOpen','sceIoWrite','sceIoClose','sceKernelExitProcess'}


def prepare(fixtures,output):
    evidence=json.loads((fixtures/'verification.json').read_text());assert evidence['status']=='PASS'
    wanted={(rate,ch,mode) for rate in [44100,48000] for ch in [1,2] for mode in ['adts','raw']}
    assert {(c['sample_rate'],c['channels'],c['mode']) for c in evidence['cases']}==wanted and len(evidence['cases'])==8
    lines=['#include <stdint.h>','typedef struct {const unsigned char *data;uint32_t size;} OwnedAacPacket;',
           'typedef struct {uint32_t rate,channels,adts,frames;const OwnedAacPacket *packets;const int16_t *reference;} OwnedAacCase;']
    def array(name,kind,values):
        lines.append(f'static const {kind} {name}[]={{')
        lines.extend(','.join(str(v) for v in values[i:i+16])+',' for i in range(0,len(values),16));lines.append('};')
    cases=[];rows=[]
    for index,c in enumerate(sorted(evidence['cases'],key=lambda c:(c['sample_rate'],c['channels'],c['mode']))):
        rate,ch,mode=c['sample_rate'],c['channels'],c['mode'];name=f'owned-{rate}-{ch}-{mode}.bin'
        data=(fixtures/name).read_bytes();assert hashlib.sha256(data).hexdigest()==c['fixture_sha256'] and len(data)<65536
        magic,actual_rate,actual_ch,adts,frames=struct.unpack_from('<5I',data)
        assert (magic,actual_rate,actual_ch,adts)==(0x31434141,rate,ch,int(mode=='adts')) and frames==c['frames'] and 0<frames<=32
        packets=[];offset=20
        for frame in range(frames):
            size=struct.unpack_from('<I',data,offset)[0];offset+=4
            packet=data[offset:offset+size];assert len(packet)==size and 0<size<=(1792 if adts else 1536);offset+=size
            symbol=f'case_{index}_packet_{frame}';array(symbol,'unsigned char',packet);packets.append(f'{{{symbol},{size}}}')
        assert offset==len(data)
        reference=(fixtures/f'owned-{rate}-{ch}.s16').read_bytes();assert len(reference)==frames*1024*ch*2
        array(f'case_{index}_reference','int16_t',list(struct.unpack('<'+'h'*(len(reference)//2),reference)))
        lines.append(f'static const OwnedAacPacket case_{index}_packets[]={{'+','.join(packets)+'};')
        rows.append(f'{{{rate},{ch},{adts},{frames},case_{index}_packets,case_{index}_reference}}')
        cases.append({'sample_rate':rate,'channels':ch,'mode':mode,'frames':frames,'fixture_sha256':c['fixture_sha256'],
                      'reference_pcm_sha256':hashlib.sha256(reference).hexdigest()})
    lines+=['#define OWNED_AAC_CASES 8','static const OwnedAacCase owned_aac_cases[]={'+','.join(rows)+'};']
    header=('\n'.join(lines)+'\n').encode();(output/'owned_aac.h').write_bytes(header)
    return {'origin':'Original generated sine waves; owned host fixtures and FFmpeg PCM reference',
            'cases':cases,'reference_ffmpeg':evidence['reference_ffmpeg'],'header_sha256':hashlib.sha256(header).hexdigest()}


def build(sdk,fixtures,output):
    here=Path(__file__).resolve().parent;repo=here.parents[2];output.mkdir(parents=True,exist_ok=True)
    fixture=prepare(fixtures,output);env=dict(os.environ,VITASDK=str(sdk));env['PATH']=str(sdk/'bin')+os.pathsep+env.get('PATH','')
    stubs=output/'stubs';subprocess.run([str(sdk/'bin/vita-libs-gen'),str(here/'imports.yml'),str(stubs)],env=env,check=True)
    subprocess.run(['make','-C',str(stubs),'-j4'],env=env,check=True)
    elf,guest=output/'audiodec-aac-probe.elf',output/'audiodec-aac-probe.suprx'
    flags=['-Os','-Wall','-Wextra','-Werror','-std=gnu11','-ffreestanding','-fno-builtin','-fno-stack-protector',
           '-fno-tree-loop-distribute-patterns','-DENABLE_VITASDK_BUILD_ASSERT','-march=armv7-a','-marm',
           '-mfloat-abi=softfp','-mfpu=neon','-nostdlib','-Wl,-q,-e,module_start,-z,noexecstack']
    subprocess.run([str(sdk/'bin/arm-vita-eabi-gcc'),*flags,'-I'+str(repo/'include'),'-I'+str(output),str(here/'main.c'),
                    '-L'+str(stubs),'-laac_probe_stub','-lSceAudiodec_stub','-lSceIofilemgr_stub','-lSceLibKernel_stub',
                    '-lgcc','-o',str(elf)],check=True,env=env)
    creation=subprocess.check_output([str(sdk/'bin/vita-elf-create'),'-vv','-e',str(here/'exports.yml'),str(elf),str(guest)],stderr=subprocess.STDOUT,text=True,env=env)
    (output/'creation.txt').write_text(creation)
    imports=re.findall(r'library_nid=(0x[0-9a-fA-F]+).*?target_nid=(0x[0-9a-fA-F]+) \((\w+)\)',creation)
    assert {name for _,_,name in imports}==EXPECTED and len(imports)==len(EXPECTED)
    source='\n'.join(p.read_text() for p in (repo/'source').rglob('*.c'))
    libraries={name:int(nid,16) for name,nid in re.findall(r'DECLARE_LIBRARY\(\s*(\w+)\s*,\s*(0x[0-9a-fA-F]+)',source)}
    exports={(libraries[lib],int(nid,16)) for lib,nid in re.findall(r'EXPORT(?:_FUNC)?\(\s*(\w+)\s*,\s*(0x[0-9a-fA-F]+)',source) if lib in libraries}
    for lib,nid,name in imports:assert (int(lib,16),int(nid,16)) in exports,name
    spec=importlib.util.spec_from_file_location('guest',repo/'tools/guest_elf.py');helper=importlib.util.module_from_spec(spec);spec.loader.exec_module(helper)
    assert helper.validate_guest(guest.read_bytes())['function_imports']==len(EXPECTED)
    manifest={'version':1,'fixture':fixture,'report':'audiodec-aac-probe-v1.txt','imports':sorted(EXPECTED),
              'guest_sha256':hashlib.sha256(guest.read_bytes()).hexdigest(),'source_sha256':hashlib.sha256((here/'main.c').read_bytes()).hexdigest(),
              'hardware_execution':'not performed by builder'}
    (output/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n');print(json.dumps(manifest,indent=2))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--sdk',type=Path,required=True)
    p.add_argument('--fixtures',type=Path,required=True);p.add_argument('--output',type=Path,required=True)
    a=p.parse_args();build(a.sdk,a.fixtures,a.output)
