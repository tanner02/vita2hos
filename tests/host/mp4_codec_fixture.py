"""Original structural avc1/mp4a files; configuration records, no playable frames."""
from pathlib import Path
import runpy
import struct
import sys

output = Path(sys.argv[1])
old = sys.argv
try:
    sys.argv = [str(Path(__file__).with_name('mp4_session_fixture.py')), str(output.with_name('mp4_raw_unused.h'))]
    scope = runpy.run_path(sys.argv[0])
finally:
    sys.argv = old
box, full, u32 = scope['box'], scope['full'], scope['u32']

def descriptor(tag, data):
    size = len(data)
    return bytes([tag, 0x80 | ((size >> 21) & 127), 0x80 | ((size >> 14) & 127), 0x80 | ((size >> 7) & 127), size & 127])+data

def rewrite(raw, entry, audio, offset, references=False):
    result, at = b'', 0
    while at < len(raw):
        size, name = struct.unpack_from('>I4s', raw, at)
        assert size >= 8 and at+size <= len(raw)
        body = raw[at+8:at+size]
        if name in [b'moov', b'trak', b'mdia', b'minf', b'stbl']:
            body = rewrite(body, entry, audio, offset, references)
            if name == b'stbl' and references:
                body += full('stss', u32(2)+u32(1)+u32(2))
        elif name == b'stsd':
            body = b'\0'*4+u32(1)+entry
        elif name == b'hdlr' and audio:
            body = body[:8]+b'soun'+body[12:]
        elif name == b'stco':
            body = body[:8]+u32(offset)
        elif name == b'stsz' and references:
            body = body[:12]+u32(6)+u32(6)
        result += struct.pack('>I4s', len(body)+8, name)+body
        at += size
    return result

text = '/* Original codec configuration samples; raw dummy media. */\n'
for kind in ['avc', 'audio', 'audio_nodsi', 'avc_refs', 'avc_refs_two', 'audio_32']:
    if kind.startswith('avc'):
        header = bytearray(78)
        header[6:8] = b'\0\1'
        struct.pack_into('>HH', header, 24, 320, 240)
        config = bytes([1, 66, 0, 30, 255, 225, 0, 4, 0x67, 0x42, 0, 30, 1, 0, 2, 0x68, 0x80])
        entry = box('avc1', header+box('avcC', config))
    else:
        header = bytearray(28)
        header[6:8] = b'\0\1'
        struct.pack_into('>HH', header, 16, 2, 16)
        struct.pack_into('>I', header, 24, 44100 << 16)
        config = b'\x12\x10' if kind in ['audio', 'audio_32'] else b''
        decoder = bytes([0x40 if config else 0x6b, 0x15, 0, 0, 0])+u32(128000)+u32(96000)
        if config:
            decoder += descriptor(5, config)
        es = descriptor(3, b'\0\1\0'+descriptor(4, decoder)+descriptor(6, b'\2'))
        entry = box('mp4a', header+full('esds', es))
    references = kind.startswith('avc_refs')
    tracks = 32 if kind.endswith('_32') else (2 if kind.endswith('_two') else 1)
    audio = not kind.startswith('avc')
    provisional = rewrite(scope['movie'](0, tracks=tracks), entry, audio, 0, references)
    payload = len(scope['ftyp'])+len(provisional)+8
    samples = b'\0\0\0\2\x65\x88\0\0\0\2\x65\x99' if references else b'ONEBYTES'
    data = scope['ftyp']+rewrite(scope['movie'](0, tracks=tracks), entry, audio, payload, references)+box('mdat', samples)
    text += 'static const unsigned char codec_'+kind+'[]={'+','.join(str(v) for v in data)+'};\n'
    text += f'#define CODEC_{kind.upper()}_PAYLOAD {payload}u\n'
    text += f'#define CODEC_{kind.upper()}_SIZES {data.index(b"stsz")+16}u\n'
    text += 'static const unsigned char config_'+kind+'[]={'+(','.join(str(v) for v in config) if config else '0')+'};\n'
output.write_text(text)
