"""Build owned MP4-to-AVC integration guest; audit imports, never deploy."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import subprocess
from fixture import generate


def build(sdk, output, stream_info=False, thread_sampling=False, legacy_memory=False):
    if thread_sampling and legacy_memory:
        raise ValueError('select either thread sampling or legacy memory')
    if thread_sampling or legacy_memory:
        stream_info = True
    here = Path(__file__).resolve().parent
    repo = here.parents[2]
    output.mkdir(parents=True, exist_ok=True)
    fixture = generate(output)
    env = dict(os.environ, VITASDK=str(sdk))
    env['PATH'] = str(sdk/'bin')+os.pathsep+env.get('PATH', '')
    stubs = output/'stubs'
    subprocess.run([str(sdk/'bin/vita-libs-gen'), str(here/'imports.yml'), str(stubs)], env=env, check=True)
    subprocess.run(['make', '-C', str(stubs), '-j4'], env=env, check=True)
    source = '\n'.join(p.read_text(encoding='utf-8') for p in (repo/'source').rglob('*.c'))
    libraries = {n: int(v, 16) for n, v in re.findall(r'DECLARE_LIBRARY\(\s*(\w+)\s*,\s*(0x[0-9a-fA-F]+)', source)}
    exports = {(libraries[n], int(v, 16)) for n, v in re.findall(r'EXPORT(?:_FUNC)?\(\s*(\w+)\s*,\s*(0x[0-9a-fA-F]+)', source) if n in libraries}
    spec = importlib.util.spec_from_file_location('mp4_guest', repo/'tools/guest_elf.py')
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    expected = {'sceMp4OpenFile','sceMp4CloseFile','sceMp4StartFileStreaming','sceMp4EnableStream','sceMp4Reset','sceMp4JumpPTS','sceMp4GetNextUnit','sceMp4GetNextUnit2Ref','sceMp4GetNextUnit3Ref','sceMp4GetNextUnitData','sceMp4ReleaseBuffer','sceMp4_CB91CEBC','sceMp4_D2871F1C','sceMp4_C05DFF01','sceIoOpen','sceIoWrite','sceIoClose','sceKernelExitProcess','sceVideodecInitLibrary','sceVideodecTermLibrary','sceAvcdecQueryDecoderMemSize','sceAvcdecCreateDecoder','sceAvcdecDeleteDecoder','sceAvcdecDecode','sceAvcdecDecodeFlush','sceAvcdecDecodeStop'}
    artifacts = []
    for mode in ['legacy' if legacy_memory else 'sampling' if thread_sampling else 'metadata' if stream_info else 'normal']:
        elf, guest = output/(mode+'.elf'), output/(mode+'.suprx')
        expected_mode = expected | ({'sceMp4_D5B26179','sceMp4GetStreamInfo'} if stream_info else set())
        if legacy_memory:
            expected_mode.remove('sceVideodecInitLibrary')
            expected_mode |= {'sceVideodecQueryMemSize','sceVideodecInitLibraryWithUnmapMem',
                             'sceCodecEngineOpenUnmapMemBlock','sceCodecEngineCloseUnmapMemBlock',
                             'sceCodecEngineAllocMemoryFromUnmapMemBlock','sceCodecEngineFreeMemoryFromUnmapMemBlock',
                             'sceKernelAllocMemBlock','sceKernelGetMemBlockBase','sceKernelFreeMemBlock'}
        if thread_sampling:
            expected_mode |= {'sceKernelGetProcessTimeWide'}
        flags = ['-Os', '-Wall', '-Wextra', '-Werror', '-std=gnu11', '-ffreestanding', '-fno-builtin',
                 '-fno-stack-protector', '-fno-tree-loop-distribute-patterns', '-DENABLE_VITASDK_BUILD_ASSERT',
                 '-march=armv7-a', '-marm', '-mfloat-abi=softfp', '-mfpu=neon', '-nostdlib',
                 '-Wl,-q,-e,module_start,-z,noexecstack']
        if stream_info:
            flags += ['-DMP4_TRACE_INFO_PROBE']
        if thread_sampling:
            flags += ['-DMP4_THREAD_SPIN']
        if legacy_memory:
            flags += ['-DMP4_LEGACY_MEMORY_PROBE']
        subprocess.run([str(sdk/'bin/arm-vita-eabi-gcc'), *flags,
                        '-I'+str(repo/'include'), '-I'+str(output), str(here/'main.c'), '-L'+str(stubs),
                        '-lmp4_pipeline_stub', '-lSceVideodec_stub', '-lSceIofilemgr_stub', '-lSceLibKernel_stub', '-lgcc', '-o', str(elf)], env=env, check=True)
        creation = subprocess.check_output([str(sdk/'bin/vita-elf-create'), '-vv', '-e', str(here/'exports.yml'),
                                           str(elf), str(guest)], env=env, stderr=subprocess.STDOUT, text=True)
        (output/(mode+'-creation.txt')).write_text(creation)
        imports = re.findall(r'library_nid=(0x[0-9a-fA-F]+).*?target_nid=(0x[0-9a-fA-F]+) \((\w+)\)', creation)
        assert {name for _, _, name in imports} == expected_mode
        for lib, nid, name in imports:
            assert (int(lib, 16), int(nid, 16)) in exports, name
        assert helper.validate_guest(guest.read_bytes())['function_imports'] == len(imports)
        artifacts.append({'mode': mode, 'file': guest.name, 'sha256': hashlib.sha256(guest.read_bytes()).hexdigest(),
                          'imports': sorted(expected_mode), 'report': 'mp4-decode-probe-v3.txt' if legacy_memory else 'mp4-decode-probe-v2.txt' if stream_info else 'mp4-decode-probe-v1.txt'})
    manifest = {'version': 3 if legacy_memory else 2 if stream_info else 1, 'fixture': fixture, 'artifacts': artifacts,
                'source_sha256': hashlib.sha256((here/'main.c').read_bytes()).hexdigest(),
                'sdk_callback_header_sha256': hashlib.sha256((sdk/'arm-vita-eabi/include/psp2/avplayer.h').read_bytes()).hexdigest(),
                'hardware_execution': 'not performed by builder'}
    (output/'manifest.json').write_text(json.dumps(manifest, indent=2)+'\n')
    if thread_sampling:
        symbols = subprocess.check_output([str(sdk/'bin/arm-vita-eabi-nm'),'-S',str(elf)],text=True)
        match = re.search(r'^([0-9a-f]+) ([0-9a-f]+) [tT] thread_probe_chunk$',symbols,re.M)
        assert match and 0 < int(match[2],16) <= 64
        manifest['thread_sampling'] = {'chunk_symbol':int(match[1],16),'chunk_bytes':int(match[2],16),
            'report':'thread-probe-fixture-v1.txt','hold_microseconds':4000000}
        (output/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
    print(json.dumps(manifest, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sdk', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--stream-info', action='store_true')
    parser.add_argument('--thread-sampling', action='store_true')
    parser.add_argument('--legacy-memory', action='store_true')
    args = parser.parse_args()
    build(args.sdk, args.output, args.stream_info, args.thread_sampling, args.legacy_memory)
