"""Compare retained AVC/AAC config bytes with ffprobe on generated original media.

Optional integration check; requires host ffmpeg/libx264/AAC and ffprobe.
Use --binary built from tests/host/mp4_session.c. No external game media.
Config output is collected after the session closes. This does not execute
Switch code, validate private Sony layouts or claim native AAC decoding.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess


def run(args):
    return subprocess.check_output([str(x) for x in args], text=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--binary', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    args = p.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    results = []
    for name, rate, channels, video in [('mono44100', 44100, 1, False), ('stereo48000', 48000, 2, False),
                                        ('avc_aac', 48000, 2, True)]:
        target = args.output/(name+'.mp4')
        command = ['ffmpeg', '-hide_banner', '-loglevel', 'error', '-y', '-f', 'lavfi', '-i', 'sine=frequency=440:duration=0.25']
        if video:
            command += ['-f', 'lavfi', '-i', 'testsrc2=size=64x48:rate=12:duration=0.25', '-map', '1:v:0', '-map', '0:a:0',
                        '-c:v', 'libx264', '-pix_fmt', 'yuv420p', '-profile:v', 'high']
        command += ['-c:a', 'aac', '-ar', str(rate), '-ac', str(channels), '-movflags', '+faststart', target]
        run(command)
        expected = json.loads(run(['ffprobe', '-v', 'error', '-show_streams', '-show_data_hash', 'sha256', '-of', 'json', target]))['streams']
        output = run([args.binary, target])
        (args.output/(name+'-configs.txt')).write_text(output)
        configs = []
        for line in output.splitlines():
            _, index, kind, entry, size, data = line.split()
            index, kind, entry, size = map(int, (index, kind, entry, size))
            actual = bytes.fromhex(data) if data != '-' else b''
            stream = expected[index]
            assert len(actual) == size == stream['extradata_size']
            digest = hashlib.sha256(actual).hexdigest()
            assert stream['extradata_hash'] == 'SHA256:'+digest, (target, index, 'config byte mismatch')
            assert (kind, entry) == ((0, int.from_bytes(b'avc1', 'big')) if stream['codec_name'] == 'h264' else (1, int.from_bytes(b'mp4a', 'big')))
            configs.append({'stream': index, 'codec': stream['codec_name'], 'bytes': size, 'sha256': digest})
        assert len(configs) == len(expected)
        results.append({'file': target.name, 'sha256': hashlib.sha256(target.read_bytes()).hexdigest(), 'configs': configs})
    report = {'status': 'PASS', 'comparison': 'Every retained avcC/DecoderSpecificInfo byte equals ffprobe extradata, after session close',
              'ffmpeg': run(['ffmpeg', '-version']).splitlines()[0], 'cases': results,
              'native_execution': 'not performed; host implementation integration check'}
    (args.output/'verification.json').write_text(json.dumps(report, indent=2)+'\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
