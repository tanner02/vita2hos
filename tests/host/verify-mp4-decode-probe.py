"""Run the owned MP4/AVC guest source through real HLE providers on the host."""
import argparse
import importlib.util
import json
from pathlib import Path
import subprocess


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ['ffmpeg-source', 'ffmpeg-build', 'output']:
        parser.add_argument('--'+name, type=Path, required=True)
    args = parser.parse_args()
    repo = Path(__file__).resolve().parents[2]
    probe = repo/'tests/hardware/mp4_decode_probe'
    assert (args.ffmpeg_source/'RELEASE').read_text().strip() == '8.0.1'
    assert '-fsanitize=address,undefined' in (args.ffmpeg_build/'ffbuild/config.mak').read_text()
    args.output.mkdir(parents=True, exist_ok=True)
    fixture = load('mp4_decode_fixture', probe/'fixture.py').generate(args.output)
    sources = [repo/'tests/host/mp4_decode_probe.c', repo/'source/video_frame.c',
               repo/'source/avc_decoder.c', repo/'source/avc_decoder_lock.c']
    includes = [repo/p for p in ['tests/host/stubs', 'include', 'external/mlib', 'external/vita-headers/include']]
    includes += [args.ffmpeg_build, args.ffmpeg_source, args.output]
    libraries = [args.ffmpeg_build/'libavcodec/libavcodec.a', args.ffmpeg_build/'libavutil/libavutil.a']
    binary = args.output/'mp4-decode-probe-host'
    subprocess.run(['cc', '-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter',
                    '-no-pie', '-DVITA2HOS_HAS_AVC_DECODER=1', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', *['-I'+str(p) for p in includes], *map(str, sources),
                    *map(str, libraries), '-o', str(binary), '-lm', '-pthread'], check=True)
    report = args.output/'host-report.txt'
    subprocess.run([str(binary), str(report)], check=True)
    result = load('mp4_decode_verify', probe/'verify.py').verify(report.read_text())
    result.update(fixture=fixture, scope='Host HLE source integration, not native guest execution')
    (args.output/'host-verification.json').write_text(json.dumps(result, indent=2)+'\n')
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
