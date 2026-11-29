"""Encode one on-demand thread request from freshly retrieved private status."""
import argparse
import json
from pathlib import Path
import re
import struct


def encode(status, uid, sequence=None):
    if status.get('protocol') != 1 or status.get('phase') not in ('ready', 'completed'):
        raise ValueError('observer is not ready for another request')
    if not isinstance(status.get('epoch'), str) or not re.fullmatch(r'[0-9a-fA-F]{16}', status['epoch']):
        raise ValueError('invalid launch epoch')
    if not isinstance(status.get('sequence'), str) or not re.fullmatch(r'[0-9a-fA-F]{16}', status['sequence']):
        raise ValueError('invalid previous sequence')
    epoch, previous = int(status['epoch'], 16), int(status['sequence'], 16)
    accepted = status.get('accepted')
    if type(accepted) is not int or not 0 <= accepted < 8 or status.get('limit') != 8:
        raise ValueError('observer request limit reached or invalid status')
    if sequence is None:
        sequence = previous + 1
    if not epoch or type(sequence) is not int or not previous < sequence <= 0xffffffffffffffff:
        raise ValueError('sequence must increase without wrapping')
    if type(uid) is not int or not 0 < uid <= 0x7fffffff:
        raise ValueError('UID must be a positive signed 32-bit guest UID')
    return struct.pack('<8sQQII', b'V2HTHR1\n', epoch, sequence, uid, 0)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--status-file', type=Path, required=True)
    parser.add_argument('--uid', type=lambda value: int(value, 0), required=True)
    parser.add_argument('--sequence', type=lambda value: int(value, 0))
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    payload = encode(json.loads(args.status_file.read_text()), args.uid, args.sequence)
    with args.output.open('xb') as stream:
        stream.write(payload)
    print(f'Created {len(payload)}-byte request; upload through authenticated SD access, then verify completion and report.')
