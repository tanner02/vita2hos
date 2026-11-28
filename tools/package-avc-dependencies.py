"""Bundle exact FFmpeg source/licenses/config and native static relink inputs.

Read-only with respect to source, native build and SDK. Run under Linux/WSL;
--sysroot maps paths recorded by the native build's chroot. No SDK installation,
keys, guest media or environment dumps are copied. Only link .o/.obj/.a inputs.
"""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import shlex
import subprocess
import tarfile
import zipfile

FFMPEG_SHA = '05ee0b03119b45c0bdb4df654b96802e909e0a752f72e4fe3794f487229e5a41'

RELINK = '''"""Relink with an installed devkitPro ARM32 toolchain and replacement FFmpeg archives."""
import argparse,json,os
from pathlib import Path
import subprocess
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--devkitpro',type=Path,required=True)
p.add_argument('--output',type=Path,required=True)
p.add_argument('--avcodec',type=Path)
p.add_argument('--avutil',type=Path)
a=p.parse_args();root=Path(__file__).resolve().parent
args=json.loads((root/'argv.json').read_text())
for i,arg in enumerate(args):
    arg=arg.replace('${DEVKITPRO}',str(a.devkitpro.resolve())).replace('${OUTPUT}',str(a.output.resolve()))
    if arg.startswith('@/'):
        arg=str(root/arg[2:])
        if a.avcodec and args[i]=='@/inputs/ffmpeg/libavcodec.a':arg=str(a.avcodec.resolve())
        if a.avutil and args[i]=='@/inputs/ffmpeg/libavutil.a':arg=str(a.avutil.resolve())
    args[i]=arg
env=dict(os.environ,DEVKITPRO=str(a.devkitpro.resolve()))
a.output.parent.mkdir(parents=True,exist_ok=True)
subprocess.run(args,cwd=root,env=env,check=True)
'''


def digest(data):
    return hashlib.sha256(data).hexdigest()


def source_files(archive_path, source):
    """Require unmodified upstream regular files; preserve the original tar."""
    expected = set()
    with tarfile.open(archive_path) as archive:
        for member in archive.getmembers():
            rel = PurePosixPath(member.name)
            if rel.is_absolute() or '..' in rel.parts or not rel.parts or rel.parts[0] != 'ffmpeg-8.0.1':
                raise ValueError('Unsafe or unexpected FFmpeg archive path')
            if member.issym() or member.islnk():
                raise ValueError('Unexpected source archive link')
            if not member.isfile():
                continue
            local = source.joinpath(*rel.parts[1:])
            if local.read_bytes() != archive.extractfile(member).read():
                raise ValueError('FFmpeg source differs from pinned archive: ' + str(rel))
            expected.add(local.resolve())
    actual = {path.resolve() for path in source.rglob('*') if path.is_file()}
    if actual != expected:
        raise ValueError('FFmpeg source has extra or missing files')


def collect(args):
    original = args.ffmpeg_archive.read_bytes()
    if digest(original) != FFMPEG_SHA:
        raise ValueError('FFmpeg archive hash does not match reviewed 8.0.1')
    source_files(args.ffmpeg_archive, args.ffmpeg_source)
    config = (args.ffmpeg_build/'config.h').read_text()
    components = (args.ffmpeg_build/'config_components.h').read_text()
    for name in ['GPL', 'NONFREE', 'VERSION3']:
        if '#define CONFIG_'+name+' 0' not in config:
            raise ValueError('Unexpected FFmpeg license configuration: '+name)
    if '#define CONFIG_H264_DECODER 1' not in components:
        raise ValueError('No H264 decoder in supplied build')
    runtime = (args.runtime_build/'vita2hos.elf').read_bytes()
    nsp = (args.runtime_build/'vita2hos.nsp').read_bytes()
    if ('vita2hos 0.4.0-'+args.commit[:7]+' (').encode() not in runtime:
        raise ValueError('Runtime stamp differs from source commit')
    application = args.source_archive.read_bytes()
    with tarfile.open(args.source_archive) as archive:
        if archive.pax_headers.get('comment') != args.commit:
            raise ValueError('Application archive must be git archive of exact runtime commit')
        for member in archive.getmembers():
            rel = PurePosixPath(member.name)
            if rel.is_absolute() or '..' in rel.parts or member.issym() or member.islnk():
                raise ValueError('Unsafe application source archive member')
    commands = subprocess.check_output(['ninja', '-t', 'commands', 'vita2hos.elf'], cwd=args.runtime_build, text=True)
    lines = [line for line in commands.splitlines() if ' -o vita2hos.elf ' in line]
    if len(lines) != 1:
        raise ValueError('Expected exactly one native ELF link command')
    tokens = shlex.split(lines[0])
    if tokens[:2] != [':', '&&'] or tokens[-2:] != ['&&', ':']:
        raise ValueError('Unexpected link command wrapper')
    tokens = tokens[2:-2]
    compiler = Path(tokens.pop(0)).name
    if compiler not in ['arm-none-eabi-g++', 'arm-none-eabi-gcc']:
        raise ValueError('Unexpected native compiler')
    def physical(path):
        path = Path(path)
        return (args.sysroot/str(path).lstrip('/') if path.is_absolute() else args.runtime_build/path).resolve()
    sdk = physical('/opt/devkitpro')
    build = args.runtime_build.resolve()
    ffmpeg = args.ffmpeg_build.resolve()
    searches = [physical(token[2:]) for token in tokens if token.startswith('-L')]
    files = {}
    inputs = {}
    def add_input(path):
        path = path.resolve()
        if path.suffix not in ['.o', '.obj', '.a']:
            raise ValueError('Only native link object/archive inputs may be copied')
        if path.is_relative_to(ffmpeg):
            name = 'inputs/ffmpeg/'+path.name
        elif path.is_relative_to(build):
            name = 'inputs/build/'+path.relative_to(build).as_posix()
        elif path.is_relative_to(sdk):
            name = 'inputs/sdk/'+path.relative_to(sdk).as_posix()
        else:
            raise ValueError('Unexpected link input outside native build/SDK: '+str(path))
        blob = path.read_bytes()
        if name in inputs and inputs[name] != digest(blob):
            raise ValueError('Colliding relink input names')
        files['relink/'+name] = blob
        inputs[name] = digest(blob)
        return '@/'+name
    argv = ['${DEVKITPRO}/devkitARM/bin/'+compiler]
    index = 0
    while index < len(tokens):
        token = tokens[index]
        index += 1
        if token == '-idirafter':
            index += 1  # compile-only include search path, unused by ELF link
        elif token == '-o':
            if tokens[index] != 'vita2hos.elf':
                raise ValueError('Unexpected ELF output')
            index += 1
            argv += ['-o', '${OUTPUT}']
        elif token.startswith('-L'):
            continue  # every explicit -l is resolved to its supplied archive
        elif token.startswith('-l'):
            candidates = [directory/('lib'+token[2:]+'.a') for directory in searches]
            path = next((path for path in candidates if path.is_file()), None)
            if path is None and token == '-lm':
                argv.append(token)  # newlib math comes with the required compiler toolchain
                continue
            if not path:
                raise ValueError('Cannot resolve static library '+token)
            argv.append(add_input(path))
        elif token.startswith('-specs='):
            if token != '-specs=/opt/devkitpro/libnx32/switch32.specs':
                raise ValueError('Unexpected native specs')
            argv.append('-specs=${DEVKITPRO}/libnx32/switch32.specs')
        elif token.startswith('-Wl,-Map,'):
            argv.append('-Wl,-Map,${OUTPUT}.map')
        elif not token.startswith('-'):
            argv.append(add_input(physical(token)))
        else:
            argv.append(token)
    if not all('inputs/ffmpeg/'+name in inputs for name in ['libavcodec.a', 'libavutil.a']):
        raise ValueError('Runtime link does not use supplied FFmpeg')
    files.update({
        'sources/ffmpeg-8.0.1.tar.xz': original,
        'sources/vita2hos-'+args.commit+'.tar': application,
        'LICENSES/FFmpeg-LGPL-2.1.txt': (args.ffmpeg_source/'COPYING.LGPLv2.1').read_bytes(),
        'LICENSES/FFmpeg-LICENSE.md': (args.ffmpeg_source/'LICENSE.md').read_bytes(),
        'relink/RELINK.py': RELINK.encode(),
        'relink/argv.json': (json.dumps(argv, indent=2)+'\n').encode(),
        'sources/ffmpeg-changes.diff': b'',
    })
    for name in ['config.h', 'config_components.h', 'ffbuild/config.mak']:
        files['ffmpeg-build/'+name] = (args.ffmpeg_build/name).read_bytes()
    text = ('This build uses FFmpeg 8.0.1 under LGPL 2.1 or later.\n'
            'FFmpeg source is unmodified and checked byte-for-byte against the pinned upstream archive.\n'
            'See LICENSES and sources. The application archive is the exact runtime Git revision.\n'
            'FFmpeg configuration is in ffmpeg-build; the source archive includes tools/build-avc-ffmpeg.sh.\n'
            'For relinking, use the same publicly available devkitPro ARM32 toolchain/libnx32 SDK.\n'
            'Run: python3 relink/RELINK.py --devkitpro /path/to/devkitpro --output /path/to/vita2hos.elf\n'
            'Optional --avcodec and --avutil select replacement static archives built for the same ABI.\n'
            'Application and non-toolchain library inputs are supplied. Compiler math/runtime/startup files\n'
            'and the libnx linker scripts come from the installed SDK. No SDK installation is copied.\n'
            'Repackage a replacement ELF with normal open-source libnx tools; console keys are not included.\n'
            'This bundle is build material, not proof of native execution or complete API compatibility.\n'
            'FFmpeg: https://ffmpeg.org/ ; source: https://ffmpeg.org/releases/ffmpeg-8.0.1.tar.xz\n')
    files['README.txt'] = text.encode()
    manifest = {'version': 1, 'runtime_commit': args.commit, 'runtime_elf_sha256': digest(runtime),
                'sdk_nsp_sha256': digest(nsp), 'ffmpeg_archive_sha256': FFMPEG_SHA,
                'application_archive_sha256': digest(application), 'relink_inputs': inputs,
                'files': {name: digest(blob) for name, blob in files.items()},
                'hardware_execution': 'not established by packaging'}
    files['manifest.json'] = (json.dumps(manifest, indent=2)+'\n').encode()
    return files, manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ['ffmpeg-archive', 'ffmpeg-source', 'ffmpeg-build', 'runtime-build', 'source-archive', 'sysroot', 'output']:
        parser.add_argument('--'+name, type=Path, required=True)
    parser.add_argument('--commit', required=True)
    args = parser.parse_args()
    if len(args.commit) != 40 or any(char not in '0123456789abcdef' for char in args.commit):
        parser.error('Expected full lowercase runtime commit')
    if args.output.exists():
        parser.error('Refusing to replace existing dependency bundle')
    files, manifest = collect(args)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(args.output, 'x', zipfile.ZIP_DEFLATED) as archive:
        for name, blob in files.items():
            archive.writestr(name, blob)
    print(json.dumps({'runtime_commit': manifest['runtime_commit'], 'files': len(files),
                      'relink_inputs': len(manifest['relink_inputs']), 'bundle_sha256': digest(args.output.read_bytes())}, indent=2))


if __name__ == '__main__':
    main()
