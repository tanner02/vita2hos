"""Build an owned ARM32 NEON comparison benchmark; audit imports, no deployment."""
import argparse,hashlib,importlib.util,json,os,re,subprocess
from pathlib import Path
def build(sdk,out):
    here=Path(__file__).resolve().parent;repo=here.parents[2];out.mkdir(parents=True,exist_ok=True)
    env=dict(os.environ,VITASDK=str(sdk));env['PATH']=str(sdk/'bin')+os.pathsep+env.get('PATH','')
    elf,guest=out/'compare.elf',out/'compare.suprx'
    subprocess.run([str(sdk/'bin/arm-vita-eabi-gcc'),'-O2','-std=gnu11','-Wall','-Wextra','-Werror',
        '-ffreestanding','-fno-builtin','-fno-stack-protector','-fno-tree-loop-distribute-patterns',
        '-march=armv7-a','-marm','-mfloat-abi=softfp','-mfpu=neon','-nostdlib',
        '-Wl,-q,-e,module_start,-z,noexecstack','-I'+str(repo/'include'),str(here/'main.c'),
        '-lSceSysmem_stub','-lSceIofilemgr_stub','-lSceLibKernel_stub','-lgcc','-o',str(elf)],env=env,check=True)
    creation=subprocess.check_output([str(sdk/'bin/vita-elf-create'),'-vv','-e',str(here/'exports.yml'),str(elf),str(guest)],env=env,stderr=subprocess.STDOUT,text=True)
    (out/'creation.txt').write_text(creation)
    imports=re.findall(r'library_nid=(0x[0-9a-fA-F]+).*?target_nid=(0x[0-9a-fA-F]+) \((\w+)\)',creation)
    expected={'sceKernelAllocMemBlock','sceKernelGetMemBlockBase','sceKernelFreeMemBlock','sceClibMemcmp','sceKernelGetProcessTimeWide','sceIoOpen','sceIoWrite','sceIoClose','sceKernelExitProcess'}
    assert {name for _,_,name in imports}==expected
    source='\n'.join(p.read_text(encoding='utf-8') for p in (repo/'source').rglob('*.c'))
    libraries={n:int(v,16) for n,v in re.findall(r'DECLARE_LIBRARY\(\s*(\w+)\s*,\s*(0x[0-9a-fA-F]+)',source)}
    exports={(libraries[n],int(v,16)) for n,v in re.findall(r'EXPORT(?:_FUNC)?\(\s*(\w+)\s*,\s*(0x[0-9a-fA-F]+)',source) if n in libraries}
    for lib,nid,name in imports:assert (int(lib,16),int(nid,16)) in exports,name
    spec=importlib.util.spec_from_file_location('guest',repo/'tools/guest_elf.py');helper=importlib.util.module_from_spec(spec);spec.loader.exec_module(helper)
    assert helper.validate_guest(guest.read_bytes())['function_imports']==len(imports)
    manifest={'module_sha256':hashlib.sha256(guest.read_bytes()).hexdigest(),'imports':sorted(expected),
        'source_sha256':hashlib.sha256((here/'main.c').read_bytes()).hexdigest(),
        'comparison_header_sha256':hashlib.sha256((repo/'include/byte_equal.h').read_bytes()).hexdigest(),
        'report':'byte-compare-bench-v1.txt','hardware_execution':'not performed by builder'}
    (out/'manifest.json').write_text(json.dumps(manifest,indent=2));print(json.dumps(manifest,indent=2))
if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--sdk',type=Path,required=True);p.add_argument('--output',type=Path,required=True);a=p.parse_args();build(a.sdk,a.output)
