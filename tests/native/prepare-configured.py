"""Prepare an owned mip-chain + raw framebuffer configured replay oracle."""
import argparse
import hashlib
import json
from pathlib import Path
import math
import struct

WIDTH, HEIGHT = 960, 544
VERTEX = '#version 430\nlayout(location=0) in vec4 position;void main(){gl_Position=position;}\n'
FRAGMENT = '''#version 430
layout(binding=7) uniform sampler2D filltex;
layout(binding=3) uniform sampler2D cliptex;
layout(binding=0,rgba8) uniform coherent readonly image2D initial_color;
layout(location=0) out vec4 color;
void main(){
 float level=floor(gl_FragCoord.x*9.0/960.0);
 vec4 fill=textureLod(filltex,vec2(0.5),level);
 vec4 clip=textureLod(cliptex,vec2(0.5),0.0);
 vec4 initial=imageLoad(initial_color,ivec2(gl_FragCoord.xy));
 color=vec4(fill.r,clip.r,initial.r,initial.a);
}
'''


def fixture():
    # SWIZZLED UBC3_ABGR, BGR gamma, nine levels, linear min/mag,
    # nearest mip selection, repeat, LOD bias zero. Source blocks are constant
    # within each mip, so Morton order does not change any block's value.
    bc3 = (0x80000000 | (1 << 27) | (31 << 21) | (8 << 17) | (1 << 10) | (1 << 12),
           (7 << 24) | (8 << 16) | 8, 0, 0x80000000)
    # Linear U8_RRR1 2x2, clamp, linear min/mag; source stride is eight.
    clip = ((31 << 21) | (1 << 10) | (1 << 12) | (2 << 6) | (2 << 3),
            0x60001001, 0, 0xd0000000)
    levels = []
    for level in range(9):
        extent = max(1, 256 >> level)
        blocks = max(1, (extent + 3) // 4) ** 2
        endpoint = 0xf800 if level & 1 else 0
        block = bytes([255, 0]) + bytes(6) + struct.pack('<HHI', endpoint, endpoint, 0)
        levels.append(block * blocks)
    texture = b''.join(levels)
    assert len(texture) == 87408
    config = b'V2HRP001' + struct.pack('<6I', WIDTH, HEIGHT, WIDTH*4, 1, 2, 0)
    config += struct.pack('<6I', 7, *bc3, len(texture))
    config += struct.pack('<6I', 3, *clip, 16)
    initial = bytearray()
    expected = bytearray()
    for y in range(HEIGHT):
        red = (0, 64, 128, 255)[(y // 17) % 4]
        alpha = (64, 192)[(y // 23) % 2]
        linear = red / 255.0
        encoded = linear * 12.92 if linear <= 0.0031308 else 1.055 * linear ** (1 / 2.4) - 0.055
        blue = math.floor(encoded * 255 + 0.5)
        for x in range(WIDTH):
            initial.extend((red, (x // 13) & 255, 37, alpha))
            expected.extend((255 if ((2*x+1) * 9 // (2*WIDTH)) & 1 else 0, 255, blue, alpha))
    vertices = b''.join(struct.pack('<14f', x,y,0,1,*([0]*10))
                        for x,y in [(-1,-1),(1,-1),(1,1),(-1,1)])
    return {'replay-config.bin': config, 'initial-color.bin': initial,
            'texture-0.bin': texture, 'texture-1.bin': bytes([255]*16),
            'vertex.glsl': VERTEX.encode(), 'fragment.glsl': FRAGMENT.encode(),
            'vertex.bin': vertices, 'indices.bin': struct.pack('<6H',0,1,3,3,1,2),
            'vertex-uniform.bin': bytes(208), 'vertex-common.bin': bytes(36),
            'fragment-common.bin': bytes(20), 'expected.bin': expected}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    assets = fixture()
    for name,data in assets.items():
        (args.output/name).write_bytes(data)
    (args.output/'owned-manifest.json').write_text(json.dumps({
        'scope': 'Owned configured native replay; nine BC3 sRGB levels, R8 swizzle, raw initial image reads, sRGB render writes',
        'files': {name: {'bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest()} for name,data in assets.items()},
        'oracle': 'Pass 0 full-frame magenta; passes 1-4 match expected R/G/A exactly and B within one UNORM8 unit for sRGB conversion rounding.',
        'limitations': 'Constant BC3 blocks test level placement and endpoint sampling, not interpolation or Vita equivalence.'},indent=2)+'\n')
    print('Prepared owned nine-mip BC3 and initial-framebuffer replay.')

if __name__ == '__main__':
    main()
