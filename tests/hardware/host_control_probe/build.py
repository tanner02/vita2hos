"""Build owned busy/returning guests for native remote-stop verification."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import subprocess


def build(sdk, output):
    here = Path(__file__).resolve().parent
    repo = here.parents[2]
    output.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, VITASDK=str(sdk))
    env['PATH'] = str(sdk/'bin')+os.pathsep+env.get('PATH', '')
    spec = importlib.util.spec_from_file_location('guest_elf', repo/'tools/guest_elf.py')
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    artifacts = []
    for mode in ['busy', 'returning']:
        elf, guest = output/(mode+'.elf'), output/(mode+'.suprx')
        flags = ['-Os', '-Wall', '-Wextra', '-Werror', '-ffreestanding', '-fno-builtin',
                 '-fno-stack-protector', '-march=armv7-a', '-marm', '-mfloat-abi=softfp',
                 '-mfpu=neon', '-nostdlib', '-Wl,-q,-e,module_start,-z,noexecstack']
        if mode == 'returning':
            flags += ['-DRETURN_AFTER_READY']
        subprocess.run([str(sdk/'bin/arm-vita-eabi-gcc'), *flags, str(here/'main.c'),
                        '-lSceIofilemgr_stub', '-lSceLibKernel_stub', '-lgcc', '-o', str(elf)], env=env, check=True)
        result = subprocess.run([str(sdk/'bin/vita-elf-create'), '-vv', '-e', str(here/'exports.yml'),
                                 str(elf), str(guest)], env=env, check=True, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True)
        (output/(mode+'-creation.txt')).write_text(result.stdout)
        imports = re.findall(r'target_nid=0x[0-9a-fA-F]+ \((\w+)\)', result.stdout)
        expected = {'sceIoOpen', 'sceIoWrite', 'sceIoClose'}
        if mode == 'returning':
            expected.add('sceKernelExitProcess')
        assert set(imports) == expected, imports
        data = guest.read_bytes()
        assert helper.validate_guest(data)['function_imports'] == len(imports)
        artifacts.append({'mode': mode, 'file': guest.name, 'sha256': hashlib.sha256(data).hexdigest(),
                          'imports': sorted(imports), 'execution': 'not performed'})
    (output/'manifest.json').write_text(json.dumps(artifacts, indent=2)+'\n')
    print(json.dumps(artifacts, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sdk', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    build(args.sdk, args.output)
