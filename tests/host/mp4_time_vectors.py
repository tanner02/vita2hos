"""Independent arbitrary-precision reference vectors for ARM-portable time math."""
from pathlib import Path
import random
import sys
rng = random.Random(0x4d503454)

def u(n):
    return f'UINT64_C({n})'

def s(n):
    return 'INT64_MIN' if n == -(1 << 63) else (f'-INT64_C({-n})' if n < 0 else f'INT64_C({n})')

def rounded(value, source, dest, ceil):
    n = value*dest
    return -((-n)//source) if ceil else n//source

scales = [1, 2, 3, 1000, 44100, 48000, 90000, (1 << 31), (1 << 32)-1]
text = '/* Python integer oracles: no host implementation reuse. */\n'
text += 'static const struct {uint64_t value;uint32_t from,to;unsigned ceil;bool valid;uint64_t expected;} unsigned_vectors[]={\n'
for i in range(800):
    value = rng.choice([0, 1, (1 << 63)-1, 1 << 63, (1 << 64)-1, rng.getrandbits(64)])
    source, dest = rng.choice(scales), rng.choice(scales)
    ceil = i & 1
    result = rounded(value, source, dest, ceil)
    valid = 0 <= result < (1 << 64)
    text += '{'+f'{u(value)},{source}u,{dest}u,{ceil},{str(valid).lower()},{u(result if valid else 0)}'+'},\n'
text += '};\nstatic const struct {int64_t value;uint32_t from,to;unsigned ceil;bool valid;int64_t expected;} signed_vectors[]={\n'
for i in range(800):
    value = rng.choice([0, -1, 1, -(1 << 63), (1 << 63)-1, rng.getrandbits(64)-(1 << 63)])
    source, dest = rng.choice(scales), rng.choice(scales)
    ceil = i & 1
    result = rounded(value, source, dest, ceil)
    valid = -(1 << 63) <= result < (1 << 63)
    text += '{'+f'{s(value)},{source}u,{dest}u,{ceil},{str(valid).lower()},{s(result if valid else 0)}'+'},\n'
text += '};\nstatic const struct {uint64_t origin;int64_t media,pts;uint32_t movie_scale,media_scale;unsigned ceil;bool valid;int64_t expected;} timestamp_vectors[]={\n'
for i in range(1600):
    origin = rng.choice([0, (1 << 63)-1, (1 << 64)-1, rng.getrandbits(64)])
    media = rng.choice([0, (1 << 63)-1, rng.getrandbits(63)])
    pts = rng.choice([0, -1, 1, -(1 << 63), (1 << 63)-1, rng.getrandbits(64)-(1 << 63)])
    movie_scale, media_scale = rng.choice(scales), rng.choice(scales)
    ceil = i & 1
    result = origin+rounded(pts-media, media_scale, movie_scale, ceil)
    valid = -(1 << 63) <= result < (1 << 63)
    text += '{'+f'{u(origin)},{s(media)},{s(pts)},{movie_scale}u,{media_scale}u,{ceil},{str(valid).lower()},{s(result if valid else 0)}'+'},\n'
text += '};\n'
Path(sys.argv[1]).write_text(text)
