"""Build and audit an owned public thread request fixture; never install or execute."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import subprocess


def build(sdk, output):
    sdk, output = sdk.resolve(), output.resolve()
    here = Path(__file__).resolve().parent
    repo = here.parents[2]
    output.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, VITASDK=str(sdk))
    env['PATH'] = str(sdk/'bin')+os.pathsep+env.get('PATH', '')
    elf, guest = output/'thread-request-probe.elf', output/'thread-request-probe.suprx'
    flags = ['-Os', '-Wall', '-Wextra', '-Werror', '-std=gnu11', '-ffreestanding', '-fno-builtin',
             '-fno-stack-protector', '-fno-tree-loop-distribute-patterns', '-DENABLE_VITASDK_BUILD_ASSERT',
             '-march=armv7-a', '-marm', '-mfloat-abi=softfp', '-mfpu=neon', '-nostdlib',
             '-I'+str(repo/'external/vita-headers/include'), '-Wl,-q,-e,module_start,-z,noexecstack']
    subprocess.run([str(sdk/'bin/arm-vita-eabi-gcc'), *flags, str(here/'main.c'),
                    '-lSceIofilemgr_stub', '-lSceLibKernel_stub', '-lSceKernelThreadMgr_stub',
                    '-lgcc', '-o', str(elf)], env=env, check=True)
    creation = subprocess.check_output([str(sdk/'bin/vita-elf-create'), '-vv', '-e', str(here/'exports.yml'),
                                       str(elf), str(guest)], env=env, stderr=subprocess.STDOUT, text=True)
    (output/'creation.txt').write_text(creation)
    imports = re.findall(r'library_nid=(0x[0-9a-fA-F]+).*?target_nid=(0x[0-9a-fA-F]+) \((\w+)\)', creation)
    expected = {'sceKernelCreateThread', 'sceKernelStartThread', 'sceKernelWaitThreadEnd',
                'sceKernelDeleteThread', 'sceKernelDelayThread', 'sceKernelExitProcess',
                'sceIoOpen', 'sceIoWrite', 'sceIoClose'}
    assert len(imports) == len(expected) and {n for _, _, n in imports} == expected, imports
    source = '\n'.join(p.read_text(encoding='utf-8') for p in (repo/'source').rglob('*.c'))
    libraries = {n: int(v, 16) for n, v in re.findall(r'DECLARE_LIBRARY\(\s*(\w+)\s*,\s*(0x[\da-fA-F]+)', source)}
    exports = {(libraries[l], int(v, 16), n) for l, v, n in
               re.findall(r'EXPORT\(\s*(\w+)\s*,\s*(0x[\da-fA-F]+)\s*,\s*[^,]+,\s*(\w+)\s*[,)]', source) if l in libraries}
    for library, nid, name in imports:
        assert (int(library, 16), int(nid, 16), name) in exports, (library, nid, name)
    spec = importlib.util.spec_from_file_location('netctl_guest_elf', repo/'tools/guest_elf.py')
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    data = guest.read_bytes()
    validation = helper.validate_guest(data)
    assert validation['function_imports'] == len(imports)
    nm = subprocess.check_output([str(sdk/'bin/arm-vita-eabi-nm'), '-S', str(elf)], env=env, text=True)
    (output/'symbols.txt').write_text(nm)
    spins = {}
    for address, size, kind, name in re.findall(r'^([0-9a-fA-F]+)\s+([0-9a-fA-F]+)\s+([Tt])\s+(spin_one|spin_two)$', nm, re.M):
        assert name not in spins
        spins[name] = dict(link_address='0x'+address, size=int(size, 16), symbol_kind=kind)
    assert set(spins) == {'spin_one', 'spin_two'} and all(s['size'] > 0 for s in spins.values()), spins
    manifest = dict(version=1, guest=guest.name, report='thread-request-fixture-v1.txt',
                    source_sha256=hashlib.sha256((here/'main.c').read_bytes()).hexdigest(),
                    guest_sha256=hashlib.sha256(data).hexdigest(),
                    pinned_headers={str(p.relative_to(repo)): hashlib.sha256(p.read_bytes()).hexdigest()
                                    for p in [repo/'external/vita-headers/include/psp2/kernel/threadmgr/thread.h',
                                              repo/'external/vita-headers/include/psp2common/kernel/threadmgr.h',
                                              repo/'external/vita-headers/include/psp2/io/fcntl.h',
                                              repo/'external/vita-headers/include/psp2/kernel/processmgr.h']},
                    spin_symbols=spins,
                    relocation_limitation='Link addresses are not runtime addresses. Validate PCs against reported dynamic spin pointers plus nm symbol sizes.',
                    imports=[dict(library=l, nid=n, name=s) for l, n, s in imports], validation=validation,
                    hardware_execution='not performed by builder')
    (output/'manifest.json').write_text(json.dumps(manifest, indent=2)+'\n')
    print(json.dumps(manifest, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sdk', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    build(args.sdk, args.output)
