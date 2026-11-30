"""Validate a bounded native GLSL/FPSCR capture without executing shader code."""
import argparse
import hashlib
import json
from pathlib import Path
import struct

MAX_SOURCE = 2 * 1024 * 1024
HEADER = struct.Struct('<8sQ8I20s20s')


def decode(raw, identity=None):
    if not HEADER.size < len(raw) <= HEADER.size + MAX_SOURCE:
        raise ValueError('Invalid native shader-text record extent')
    magic, epoch, index, stage, length, before, converted, entered, returned, success, key, digest = HEADER.unpack_from(raw)
    if magic != b'V2GXT001' or index >= 256 or stage > 5 or success > 1:
        raise ValueError('Invalid native shader-text header')
    source = raw[HEADER.size:]
    if length != len(source) or b'\0' in source or not source.lstrip().startswith(b'#version '):
        raise ValueError('Incomplete or invalid GLSL text')
    if hashlib.sha1(source).digest() != digest:
        raise ValueError('GLSL integrity mismatch')
    if identity is not None and (len(identity) > MAX_SOURCE or hashlib.sha1(identity).digest() != key):
        raise ValueError('Capture belongs to another shader input')
    fp = {}
    for name, word in zip(['conversion_entry', 'conversion_exit', 'compiler_call_entry', 'compiler_call_exit'],
                          [before, converted, entered, returned]):
        fp[name] = dict(word=f'{word:08x}', flush_to_zero=bool(word & (1 << 24)),
                        default_nan=bool(word & (1 << 25)), rounding=(word >> 22) & 3)
    return dict(epoch=f'{epoch:016x}', index=index, stage=stage, source_bytes=length,
                identity_sha1=key.hex(), glsl_sha1=digest.hex(), glsl_sha256=hashlib.sha256(source).hexdigest(),
                compiler_call_succeeded=bool(success), fpscr=fp,
                scope='Native generated GLSL and CPU FP observations; a successful call may be a cache hit; no GPU execution proof'), source


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('record', type=Path)
    parser.add_argument('--identity', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    with args.record.open('rb') as file:
        raw = file.read(HEADER.size + MAX_SOURCE + 1)
    identity = None
    if args.identity:
        with args.identity.open('rb') as file:
            identity = file.read(MAX_SOURCE + 1)
    metadata, source = decode(raw, identity)
    args.output.mkdir(parents=True, exist_ok=False)
    (args.output / 'shader.glsl').write_bytes(source)
    (args.output / 'metadata.json').write_text(json.dumps(metadata, indent=2) + '\n')
    print(json.dumps(metadata, indent=2))


if __name__ == '__main__':
    main()
