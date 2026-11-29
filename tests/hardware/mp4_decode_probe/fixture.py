"""Original MP4 with B-frames, independent decoded planes and private clock."""
import hashlib
import json
from pathlib import Path
import struct
import subprocess


def run(args):
    return subprocess.check_output(list(map(str, args)))


def array(name, data):
    return 'static const unsigned char '+name+'[]={\n'+',\n'.join(
        ','.join(str(x) for x in data[i:i+24]) for i in range(0, len(data), 24))+'\n};\n'


def f32(value):
    return struct.unpack('<f', struct.pack('<f', value))[0]


def generate(output):
    output = Path(output)
    output.mkdir(parents=True, exist_ok=True)
    movie = output/'owned.mp4'
    run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-y', '-f', 'lavfi', '-i',
         'testsrc2=size=32x32:rate=3:duration=2', '-an', '-c:v', 'libx264', '-g', '6', '-bf', '2', movie])
    probe = json.loads(run(['ffprobe', '-v', 'error', '-ignore_editlist', '1', '-show_packets',
                            '-show_streams', '-of', 'json', movie]))
    stream = probe['streams'][0]
    numerator, scale = map(int, stream['time_base'].split('/'))
    assert numerator == 1 and stream['width'] == stream['height'] == 32 and len(probe['packets']) == 6
    assert any(p['pts'] != p['dts'] for p in probe['packets'])
    ticks = sorted(int(f32(f32(int(p['pts']))*f32(90000/f32(scale)))) for p in probe['packets'])
    yuv = run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-i', movie, '-map', '0:v:0',
               '-fps_mode', 'passthrough', '-pix_fmt', 'yuv420p', '-f', 'rawvideo', '-'])
    assert len(yuv) == 6*1536
    raw = movie.read_bytes()
    header = '#define OWNED_FRAMES 6\n'+array('owned_movie', raw)+array('owned_yuv', yuv)
    header += 'static const uint64_t owned_pts[]={'+','.join(f'UINT64_C({pts})' for pts in ticks)+'};\n'
    (output/'owned_fixture.h').write_text(header)
    manifest = {'origin': 'Original FFmpeg testsrc2, no external media', 'frames': 6, 'size': [32, 32],
                'movie_sha256': hashlib.sha256(raw).hexdigest(), 'reference_yuv_sha256': hashlib.sha256(yuv).hexdigest(),
                'private_pts': ticks, 'clock_model': 'ffprobe raw packet PTS (-ignore_editlist 1), float32 90000/timebase denominator',
                'ffmpeg': run(['ffmpeg', '-version']).decode().splitlines()[0]}
    (output/'fixture.json').write_text(json.dumps(manifest, indent=2)+'\n')
    return manifest
