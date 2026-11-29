"""Build and audit the owned networking guest; never install or launch it."""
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
    elf, guest = output/'network-p2p.elf', output/'network-p2p.suprx'
    flags = ['-Os', '-Wall', '-Wextra', '-Werror', '-std=gnu11', '-ffreestanding',
             '-fno-builtin', '-fno-stack-protector', '-fno-tree-loop-distribute-patterns',
             '-DENABLE_VITASDK_BUILD_ASSERT', '-march=armv7-a', '-marm',
             '-mfloat-abi=softfp', '-mfpu=neon', '-nostdlib', '-Wl,-q,-e,module_start,-z,noexecstack']
    subprocess.run([str(sdk/'bin/arm-vita-eabi-gcc'), *flags, str(here/'main.c'),
                    '-lSceNet_stub', '-lSceIofilemgr_stub', '-lSceLibKernel_stub', '-lSceKernelThreadMgr_stub', '-lgcc',
                    '-o', str(elf)], env=env, check=True)
    creation = subprocess.check_output([str(sdk/'bin/vita-elf-create'), '-vv', '-e',
                                       str(here/'exports.yml'), str(elf), str(guest)],
                                      env=env, stderr=subprocess.STDOUT, text=True)
    (output/'creation.txt').write_text(creation)
    imports = re.findall(r'library_nid=(0x[0-9a-fA-F]+).*?target_nid=(0x[0-9a-fA-F]+) \((\w+)\)', creation)
    expected = {'sceNetHtons', 'sceNetRecv', 'sceNetConnect', 'sceNetGetsockname', 'sceIoWrite', 'sceNetTerm', 'sceNetSetsockopt', 'sceNetErrnoLoc', 'sceNetEpollCreate', 'sceNetHtonl', 'sceNetRecvfrom', 'sceKernelExitProcess', 'sceNetSocket', 'sceIoOpen', 'sceIoClose', 'sceNetSocketClose', 'sceNetBind', 'sceNetSend', 'sceNetInit', 'sceNetEpollDestroy', 'sceNetListen', 'sceNetSendto', 'sceNetEpollControl', 'sceNetEpollWait', 'sceNetAccept', 'sceNetNtohs', 'sceNetGetsockopt', 'sceKernelDelayThread'}
    assert len(imports) == len(expected) and {name for _, _, name in imports} == expected, imports
    source = '\n'.join(path.read_text(encoding='utf-8') for path in (repo/'source').rglob('*.c'))
    libraries = {name: int(nid, 16) for name, nid in
                 re.findall(r'DECLARE_LIBRARY\(\s*(\w+)\s*,\s*(0x[0-9a-fA-F]+)', source)}
    # Bind the symbol name as well as both NIDs; a different export is insufficient.
    exports = {(libraries[lib], int(nid, 16), name) for lib, nid, name in
               re.findall(r'EXPORT\(\s*(\w+)\s*,\s*(0x[0-9a-fA-F]+)\s*,\s*[^,]+,\s*(\w+)\s*[,)]', source)
               if lib in libraries}
    for lib, nid, name in imports:
        assert (int(lib, 16), int(nid, 16), name) in exports, (lib, nid, name)
    spec = importlib.util.spec_from_file_location('network_guest_elf', repo/'tools/guest_elf.py')
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    validation = helper.validate_guest(guest.read_bytes())
    assert validation['function_imports'] == len(imports)
    manifest = {'version': 1, 'file': guest.name, 'report': 'network-p2p-probe-v1.txt',
                'sha256': hashlib.sha256(guest.read_bytes()).hexdigest(),
                'source_sha256': hashlib.sha256((here/'main.c').read_bytes()).hexdigest(),
                'imports': [{'library': lib, 'nid': nid, 'name': name} for lib, nid, name in imports],
                'validation': validation, 'hardware_execution': 'not performed by builder'}
    (output/'manifest.json').write_text(json.dumps(manifest, indent=2)+'\n')
    print(json.dumps(manifest, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sdk', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    build(args.sdk, args.output)
