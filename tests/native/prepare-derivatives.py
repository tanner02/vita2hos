"""Prepare an original, game-independent vertical derivative GPU oracle."""
import argparse
from pathlib import Path
import struct

VERTEX = '''#version 430
layout(location=0) in vec4 position;
void main(){gl_Position=position;}
'''
FRAGMENT = '''#version 430
layout(location=0) out vec4 color;
void main(){
    vec2 direct=vec2(dFdx(gl_FragCoord.x),dFdy(gl_FragCoord.y));
    float bits=uintBitsToFloat(packHalf2x16(gl_FragCoord.xy/16.0));
    vec2 half_value=unpackHalf2x16(floatBitsToUint(bits));
    color=vec4(direct*0.25+0.5,
               dFdx(half_value.x)*4.0+0.5,
               dFdy(half_value.y)*4.0+0.5);
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    vertices = b''.join(struct.pack('<14f', x, y, 0, 1, *([0] * 10))
                        for x, y in [(-1, -1), (1, -1), (1, 1), (-1, 1)])
    assets = {'vertex.glsl': VERTEX.encode(), 'fragment.glsl': FRAGMENT.encode(),
              'vertex.bin': vertices, 'indices.bin': struct.pack('<6H', 0, 1, 3, 3, 1, 2),
              'vertex-uniform.bin': bytes(208), 'vertex-common.bin': bytes(36),
              'fragment-common.bin': bytes(20), 'atlas.bin': bytes(1024 * 2048),
              'clip.bin': bytes(4), 'expected.bin': bytes([191] * (960 * 544 * 4))}
    for name, data in assets.items():
        (args.output / name).write_bytes(data)
    print('Prepared owned full-screen oracle: RGBA(191,191,191,191) at opt 0–3; magenta coverage control.')


if __name__ == '__main__':
    main()
