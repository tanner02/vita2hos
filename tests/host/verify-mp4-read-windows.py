"""Generate owned H264/AAC MP4s and compare direct versus four-window sessions.

Requires a host C compiler with ASan/UBSan, FFmpeg/libx264/AAC and Python 3.
No external media, guest code or hardware is used. All artifacts stay in output-dir.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess


def run(command, **kwargs):
    return subprocess.check_output([str(part) for part in command], text=True, **kwargs)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', type=Path, default=Path('cc'))
    parser.add_argument('--ffmpeg', type=Path, default=Path('ffmpeg'))
    parser.add_argument('--output-dir', type=Path, required=True)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    output = args.output_dir.resolve()
    output.mkdir(parents=True, exist_ok=True)
    binary = output/'mp4_read_windows'
    units = ['box', 'movie', 'samples', 'input', 'session', 'avc', 'audio', 'time']
    compile_command = [args.cc, '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                       '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                       '-fno-omit-frame-pointer', '-pthread', '-I'+str(root/'tests/host/stubs'),
                       '-I'+str(root/'include'), '-I'+str(root/'external/vita-headers/include'),
                       root/'tests/host/mp4_read_windows.c']
    compile_command += [root/('source/mp4_'+unit+'.c') for unit in units]
    compile_command += ['-o', binary]
    run(compile_command)
    ordinary = output/'owned-interleaved.mp4'
    run([args.ffmpeg, '-hide_banner', '-loglevel', 'error', '-y', '-f', 'lavfi', '-i',
         'testsrc2=size=320x240:rate=30:duration=6', '-f', 'lavfi', '-i',
         'sine=frequency=440:sample_rate=48000:duration=6', '-map', '0:v:0', '-map', '1:a:0',
         '-c:v', 'libx264', '-preset', 'veryfast', '-crf', '18', '-pix_fmt', 'yuv420p',
         '-g', '30', '-c:a', 'aac', '-b:a', '128k', '-shortest', ordinary])
    faststart = output/'owned-interleaved-faststart.mp4'
    run([args.ffmpeg, '-hide_banner', '-loglevel', 'error', '-y', '-i', ordinary,
         '-map', '0', '-c', 'copy', '-movflags', '+faststart', faststart])
    environment = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:halt_on_error=1',
                       UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    results = []
    for fixture in (ordinary, faststart):
        assert fixture.stat().st_size > 4*65536, fixture
        rows, counts = {}, {}
        for mode in ('direct', 'cached'):
            text = run([binary, fixture, mode], env=environment)
            (output/(fixture.stem+'-'+mode+'.txt')).write_text(text)
            lines = text.splitlines()
            rows[mode] = [line for line in lines if line.startswith(('TRACK ', 'PACKET '))]
            counts[mode] = json.loads(lines[-1])
            assert sum(line.startswith('PACKET ') for line in rows[mode]) == counts[mode]['packets']
        assert rows['direct'] == rows['cached'], (fixture, 'packet metadata/payload mismatch')
        assert counts['cached']['callback_calls'] < counts['direct']['callback_calls'], (fixture, counts)
        # Read-ahead can transfer more bytes than exact direct reads after eviction.
        # Compare this metric with the previous one-window build separately.
        assert counts['direct']['packets'] > 90
        results.append({'file': fixture.name, 'sha256': hashlib.sha256(fixture.read_bytes()).hexdigest(),
                        'direct': counts['direct'], 'cached': counts['cached']})
    report = {'status': 'PASS', 'comparison': 'All packet fields and payload bytes identical; '
              'each packet payload verified against the immutable file range', 'cases': results,
              'compile_command': [str(part) for part in compile_command]}
    (output/'verification.json').write_text(json.dumps(report, indent=2)+'\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
