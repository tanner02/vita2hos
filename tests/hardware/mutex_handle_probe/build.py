"""Build two owned SDK-boundary guests, audit metadata/imports; never execute."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import struct
import subprocess


def process_param(data):
    """Resolve actual system variable NID70FBA1E7 through file-backed PT_LOADs."""
    phoff = struct.unpack_from('<I', data, 28)[0]
    phsize, count = struct.unpack_from('<HH', data, 42)
    assert phsize == 32 and phoff+count*32 <= len(data)
    ph = [struct.unpack_from('<8I', data, phoff+i*32) for i in range(count)]
    for kind, offset, va, _, size, memory, _, _ in ph:
        if kind == 1:
            assert size <= memory and offset+size <= len(data)
    def offset(address, length):
        candidates = [o+address-v for t, o, v, _, s, _, _, _ in ph
                      if t == 1 and v <= address and address-v <= s and length <= s-(address-v)]
        assert len(candidates) == 1, (hex(address), length, candidates)
        return candidates[0]
    entry = struct.unpack_from('<I', data, 24)[0]
    segment, relative = entry >> 30, entry & 0x3fffffff
    assert segment < len(ph) and ph[segment][0] == 1 and relative+0x5c <= ph[segment][4]
    info = ph[segment][1]+relative
    top, end = struct.unpack_from('<II', data, info+36)
    assert top <= end <= ph[segment][4] and top % 4 == 0 and end % 4 == 0
    segment_va = ph[segment][2]
    matches = []
    while top < end:
        assert top+32 <= end
        record = offset(segment_va+top, 32)
        assert struct.unpack_from('<H', data, record)[0] == 32
        functions = struct.unpack_from('<H', data, record+6)[0]
        variables, tls, library, _, nids, addresses = struct.unpack_from('<6I', data, record+8)
        if library == 0:
            assert not tls
            ni, ad = offset(nids, (functions+variables)*4), offset(addresses, (functions+variables)*4)
            for i in range(functions, functions+variables):
                nid, address = struct.unpack_from('<I', data, ni+i*4)[0], struct.unpack_from('<I', data, ad+i*4)[0]
                if nid == 0x70fba1e7:
                    at = offset(address, 16)
                    size, magic, version, sdk = struct.unpack_from('<4I', data, at)
                    assert magic == 0x32505350 and size in (0x30, 0x34) and version in (5, 6)
                    assert offset(address, size) == at
                    matches.append(dict(export_nid='0x70fba1e7', address=address, file_offset=at,
                                        size=size, magic=magic, structure_version=version,
                                        sdk_file_offset=at+12, readback=sdk))
        top += 32
    assert top == end and len(matches) == 1, 'missing/ambiguous owned process parameters'
    return matches[0]


def build(sdk, output):
    sdk, output = sdk.resolve(), output.resolve()
    here = Path(__file__).resolve().parent
    repo = here.parents[2]
    output.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, VITASDK=str(sdk))
    env['PATH'] = str(sdk/'bin')+os.pathsep+env.get('PATH', '')
    elf, guest = output/'base.elf', output/'base.suprx'
    flags = ['-Os', '-Wall', '-Wextra', '-Werror', '-std=gnu11', '-ffreestanding', '-fno-builtin',
             '-fno-stack-protector', '-fno-tree-loop-distribute-patterns', '-DENABLE_VITASDK_BUILD_ASSERT',
             '-march=armv7-a', '-marm', '-mfloat-abi=softfp', '-mfpu=neon', '-nostdlib',
             '-Wl,-q,-e,module_start,-z,noexecstack']
    subprocess.run([str(sdk/'bin/arm-vita-eabi-gcc'), *flags, str(here/'main.c'),
                    '-lSceIofilemgr_stub', '-lSceLibKernel_stub', '-lSceKernelThreadMgr_stub', '-lSceProcessmgr_stub',
                    '-lgcc', '-o', str(elf)], env=env, check=True)
    creation = subprocess.check_output([str(sdk/'bin/vita-elf-create'), '-vv', '-e',
                                       str(here/'exports.yml'), str(elf), str(guest)],
                                      env=env, stderr=subprocess.STDOUT, text=True)
    (output/'creation.txt').write_text(creation)
    imports = re.findall(r'library_nid=(0x[0-9a-fA-F]+).*?target_nid=(0x[0-9a-fA-F]+) \((\w+)\)', creation)
    expected = {'sceKernelCreateMutex', 'sceKernelOpenMutex', 'sceKernelCloseMutex', 'sceKernelDeleteMutex',
                'sceKernelLockMutex', 'sceKernelTryLockMutex', 'sceKernelUnlockMutex',
                'sceKernelGetProcessParam', 'sceKernelExitProcess', 'sceIoOpen', 'sceIoWrite', 'sceIoClose'}
    assert len(imports) == len(expected) and {n for _, _, n in imports} == expected, imports
    source = '\n'.join(p.read_text(encoding='utf-8') for p in (repo/'source').rglob('*.c'))
    libraries = {n: int(v, 16) for n, v in re.findall(r'DECLARE_LIBRARY\(\s*(\w+)\s*,\s*(0x[\da-fA-F]+)', source)}
    exports = {(libraries[l], int(v, 16), n) for l, v, n in
               re.findall(r'EXPORT\(\s*(\w+)\s*,\s*(0x[\da-fA-F]+)\s*,\s*[^,]+,\s*(\w+)\s*[,)]', source) if l in libraries}
    for l, n, symbol in imports:
        assert (int(l, 16), int(n, 16), symbol) in exports, (l, n, symbol)
    spec = importlib.util.spec_from_file_location('mutex_guest_elf', repo/'tools/guest_elf.py')
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    original = guest.read_bytes()
    assert helper.validate_guest(original)['function_imports'] == len(imports)
    parameter = process_param(original)
    artifacts = []
    for variant, compiled_sdk in [('legacy', 0x030fffff), ('modern', 0x03100000)]:
        data = bytearray(original)
        at = parameter['sdk_file_offset']
        before = data[at:at+4].hex()
        struct.pack_into('<I', data, at, compiled_sdk)
        changed = [i for i, (old, new) in enumerate(zip(original, data)) if old != new]
        assert changed and set(changed) <= set(range(at, at+4))
        assert original[:at] == data[:at] and original[at+4:] == data[at+4:]
        validation = helper.validate_guest(data)
        readback = process_param(data)
        assert readback['readback'] == compiled_sdk and validation['function_imports'] == len(imports)
        target = output/(variant+'.suprx')
        target.write_bytes(data)
        audit = dict(readback, before_hex=before, after_hex=data[at:at+4].hex(), changed_offsets=changed)
        artifacts.append(dict(variant=variant, file=target.name, report=f'mutex-handle-probe-{variant}-v1.txt',
                              sha256=hashlib.sha256(data).hexdigest(), compiled_sdk=compiled_sdk,
                              process_param=audit, validation=validation))
    manifest = dict(version=1, source_sha256=hashlib.sha256((here/'main.c').read_bytes()).hexdigest(),
                    base_guest_sha256=hashlib.sha256(original).hexdigest(),
                    imports=[dict(library=l, nid=n, name=s) for l, n, s in imports], artifacts=artifacts,
                    sdk_patch_scope='Only owned system process-param NID70FBA1E7 word+0xc; DF084DFA libcparam and module SDK metadata untouched.',
                    hardware_execution='not performed by builder')
    (output/'manifest.json').write_text(json.dumps(manifest, indent=2)+'\n')
    print(json.dumps(manifest, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sdk', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    build(args.sdk, args.output)
