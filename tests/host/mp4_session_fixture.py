"""Original structural MP4 fixture with two raw samples, not codec media."""
from pathlib import Path
import struct
import sys


def u32(n):
    return struct.pack('>I', n)


def box(name, data):
    return u32(len(data)+8)+name.encode()+data


def full(name, data):
    return box(name, b'\0'*4+data)


def movie(offset, fragmented=False, tracks=1):
    mvhd = bytearray(100)
    struct.pack_into('>II', mvhd, 12, 1000, 20)
    tkhd = bytearray(84)
    struct.pack_into('>I', tkhd, 0, 1)  # enabled; other tkhd flags are independent
    struct.pack_into('>I', tkhd, 12, 1)
    struct.pack_into('>I', tkhd, 20, 20)
    mdhd = bytearray(24)
    struct.pack_into('>II', mdhd, 12, 1000, 20)
    hdlr = bytearray(24)
    hdlr[8:12] = b'vide'
    dref = full('dref', u32(1)+box('url ', u32(1)))
    entry = box('raw ', b'\0'*6+b'\0\1')
    stbl = full('stsd', u32(1)+entry)
    stbl += full('stsc', u32(1)+u32(1)+u32(2)+u32(1))
    stbl += full('stts', u32(1)+u32(2)+u32(10))
    stbl += box('ctts', u32(0x1000000)+u32(1)+u32(2)+u32(0xfffffffe))
    stbl += full('stsz', u32(0)+u32(2)+u32(3)+u32(5))
    stbl += full('stco', u32(1)+u32(offset))
    minf = box('minf', box('dinf', dref)+box('stbl', stbl))
    mdia = box('mdia', box('mdhd', mdhd)+box('hdlr', hdlr)+minf)
    traks = b''
    for index in range(tracks):
        struct.pack_into('>I', tkhd, 12, index+1)
        traks += box('trak', box('tkhd', tkhd)+mdia)
    return box('moov', box('mvhd', mvhd)+traks+(box('mvex', b'') if fragmented else b''))


ftyp = box('ftyp', b'isom'+u32(0)+b'isom')
payload = len(ftyp)+len(movie(0))+8
data = ftyp+movie(payload)+box('mdat', b'ONEBYTES')
text = '/* Generated original structural fixture; not a playable codec stream. */\n'
text += 'static const unsigned char fixture[]={'+','.join(str(v) for v in data)+'};\n'
text += f'#define FIXTURE_PAYLOAD {payload}u\n#define FIXTURE_MDAT {payload-8}u\n'
text += f'#define FIXTURE_SIZES {data.index(b"stsz")+16}u\n'
text += f'#define FIXTURE_MAPPING {data.index(b"stsc")+16}u\n'
fragmented = ftyp+movie(payload+8, True)+box('mdat', b'ONEBYTES')
text += 'static const unsigned char fixture_fragmented[]={'+','.join(str(v) for v in fragmented)+'};\n'
for tracks in [2,32]:
    track_payload = len(ftyp)+len(movie(0, tracks=tracks))+8
    track_data = ftyp+movie(track_payload, tracks=tracks)+box('mdat', b'ONEBYTES')
    text += f'static const unsigned char fixture_tracks{tracks}[]={{'+','.join(str(v) for v in track_data)+'};\n'
    text += f'#define FIXTURE_TRACKS{tracks}_PAYLOAD {track_payload}u\n'
Path(sys.argv[1]).write_text(text)
