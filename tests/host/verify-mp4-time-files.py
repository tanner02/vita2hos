"""Compare edited movie PTS with ffprobe on owned files from the sample verifier.

Consumes ordinary/faststart/signed-ctts/version1.mp4 in --input. No new media
is downloaded. Each input must have one continuous nonempty edit per track.
The C driver also asserts seek preview+read equality for every indexed sample.
This validates host ISO timing, not private Sony units or Switch playback.
"""
import argparse
from collections import defaultdict
import hashlib
import json
from pathlib import Path
import subprocess


def run(args):
    return subprocess.check_output([str(x) for x in args], text=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--binary', type=Path, required=True)
    p.add_argument('--input', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    args = p.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    cases = []
    for name in ['ordinary', 'faststart', 'signed-ctts', 'version1']:
        path = args.input/(name+'.mp4')
        output = run([args.binary, path])
        (args.output/(name+'.txt')).write_text(output)
        clocks, times = {}, defaultdict(list)
        for line in output.splitlines():
            if line.startswith('TIMELINE '):
                track, movie_scale, media_scale, duration, edited, count = map(int, line.split()[1:])
                assert count == 1 if edited else count == 0
                clocks[track] = {'movie_scale': movie_scale, 'media_scale': media_scale,
                                 'duration': duration, 'edited': bool(edited), 'edits': count}
            elif line.startswith('TIME '):
                track, index, floor_pts, ceil_pts = map(int, line.split()[1:])
                assert index == len(times[track])+1
                times[track].append((floor_pts, ceil_pts))
        expected = json.loads(run(['ffprobe', '-v', 'error', '-show_packets', '-show_streams', '-of', 'json', path]))
        packets = defaultdict(list)
        for packet in expected['packets']:
            packets[packet['stream_index']].append(packet)
        assert set(packets) == set(times) == set(clocks)
        for stream in expected['streams']:
            track = stream['index']
            numerator, denominator = map(int, stream['time_base'].split('/'))
            assert len(times[track]) == len(packets[track])
            for observed, packet in zip(times[track], packets[track]):
                n = packet['pts']*numerator*clocks[track]['movie_scale']
                reference = (n//denominator, -((-n)//denominator))
                assert observed == reference, (name, track, packet['pts'], observed, reference)
        assert any(floor < 0 for track in times.values() for floor, _ in track), 'Need negative preroll evidence'
        cases.append({'file': path.name, 'sha256': hashlib.sha256(path.read_bytes()).hexdigest(),
                      'tracks': clocks, 'packets': {str(t): len(v) for t, v in times.items()}})
    report = {'status': 'PASS', 'comparison': 'Every edited movie PTS floor/ceil equals rescaled ffprobe presentation PTS; every raw sample also seeks/rereads identically',
              'cases': cases, 'binary_sha256': hashlib.sha256(args.binary.read_bytes()).hexdigest(),
              'native_execution': 'Not performed; host ISO timing and seek integration'}
    (args.output/'verification.json').write_text(json.dumps(report, indent=2)+'\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
