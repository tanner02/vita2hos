"""Original 960x544 AVC workload; full YUV hashes and sampled float RGB oracle."""
import hashlib
import importlib.util
import json
from pathlib import Path
spec = importlib.util.spec_from_file_location('video_fixture_helpers', Path(__file__).resolve().parents[1]/'videodec_probe/fixture.py')
helpers = importlib.util.module_from_spec(spec)
spec.loader.exec_module(helpers)
emit_array, run = helpers.emit_array, helpers.run


def fnv(data):
    value = 2166136261
    for byte in data:
        value = ((value ^ byte)*16777619) & 0xffffffff
    return value


def generate(output):
    output = Path(output)
    width, height, count = 960, 544, 30
    movie = output/'owned.mp4'
    command = ['ffmpeg', '-hide_banner', '-loglevel', 'error', '-y', '-f', 'lavfi', '-i',
               f'testsrc2=size={width}x{height}:rate=30:duration=1', '-an', '-c:v', 'libx264',
               '-pix_fmt', 'yuv420p', '-g', '30', '-bf', '2', '-threads', '1', movie]
    run(command)
    info = json.loads(run(['ffprobe', '-v', 'error', '-ignore_editlist', '1', '-show_packets',
                          '-show_streams', '-of', 'json', movie]))
    stream = info['streams'][0]
    assert (stream['width'], stream['height'], len(info['packets'])) == (width, height, count)
    # FFmpeg's public bitstream filter supplies Annex B independently of the
    # runtime converter. NUT preserves the packet boundaries for ffprobe dumps.
    filtered = output/'annexb.nut'
    run(['ffmpeg', '-v', 'error', '-y', '-i', movie, '-c:v', 'copy', '-bsf:v', 'h264_mp4toannexb', filtered])
    dumps = json.loads(run(['ffprobe', '-v', 'error', '-show_packets', '-show_data', '-of', 'json', filtered]))
    assert len(dumps['packets']) == count
    packets = []
    for item in dumps['packets']:
        raw = b''.join(bytes.fromhex(line.split(':', 1)[1].strip().split('  ')[0])
                       for line in item['data'].splitlines() if ':' in line)
        assert len(raw) == int(item['size']) and raw.startswith((b'\0\0\0\1', b'\0\0\1'))
        packets.append(raw)
    reference = run(['ffmpeg', '-v', 'error', '-i', movie, '-fps_mode', 'passthrough',
                     '-pix_fmt', 'yuv420p', '-f', 'rawvideo', '-'])
    size = width*height*3//2
    assert len(reference) == count*size
    timestamps = [(int(p['pts']), int(p['dts'])) for p in info['packets']]
    assert min(dts for _, dts in timestamps) >= 0
    positions = [(x*width//8+width//16, y*height//4+height//8) for y in range(4) for x in range(8)]
    hashes, rgb = [], bytearray()
    def clip(value):
        return max(0, min(255, int(value+.5)))
    for index in range(count):
        frame = reference[index*size:(index+1)*size]
        hashes.append(fnv(frame))
        for x, y in positions:
            l = (frame[y*width+x]-16)*255/219
            u = (frame[width*height+y//2*(width//2)+x//2]-128)*255/224
            v = (frame[width*height*5//4+y//2*(width//2)+x//2]-128)*255/224
            rgb.extend((clip(l+1.402*v), clip(l-.114*1.772/.587*u-.299*1.402/.587*v), clip(l+1.772*u)))
    text = f'#define BENCH_WIDTH {width}\n#define BENCH_HEIGHT {height}\n#define BENCH_FRAMES {count}\n'
    text += emit_array('expected_rgb', rgb)
    text += 'static const unsigned sample_xy[][2]={' + ','.join(f'{{{x},{y}}}' for x, y in positions) + '};\n'
    text += 'static const uint32_t expected_hash[]={' + ','.join(str(h)+'u' for h in hashes) + '};\n'
    text += 'static const uint64_t expected_pts[]={' + ','.join(str(p)+'u' for p, _ in sorted(timestamps)) + '};\n'
    for index, packet in enumerate(packets):
        text += emit_array('packet_'+str(index), packet)
    text += 'static const struct Packet {const unsigned char *data;unsigned size;uint64_t pts,dts;} packets[]={\n'
    text += ',\n'.join(f'{{packet_{i},sizeof(packet_{i}),{pts}u,{dts}u}}' for i, (pts, dts) in enumerate(timestamps)) + '};\n'
    (output/'bench_fixture.h').write_text(text)
    manifest = {'width': width, 'height': height, 'frames': count, 'rate': 30,
                'origin': 'Original FFmpeg testsrc2; libx264 high profile with B frames',
                'ffmpeg': run(['ffmpeg', '-version']).decode().splitlines()[0],
                'movie_sha256': hashlib.sha256(movie.read_bytes()).hexdigest(),
                'reference_sha256': hashlib.sha256(reference).hexdigest(),
                'packets_sha256': [hashlib.sha256(p).hexdigest() for p in packets],
                'oracle': 'Full planar YUV FNV32 plus 32 independent float RGB sample points per frame, tolerance1'}
    (output/'fixture.json').write_text(json.dumps(manifest, indent=2)+'\n')
    return manifest
