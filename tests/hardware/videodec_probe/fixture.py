"""Generate original moving-pattern AVC AUs and independent decoded references."""
import hashlib
import json
from pathlib import Path
import subprocess


def run(args):
    return subprocess.check_output([str(value) for value in args])


def emit_array(name, raw):
    rows = [",".join(f"0x{x:02x}" for x in raw[i:i+24]) for i in range(0, len(raw), 24)]
    return f"static const unsigned char {name}[]={{\n" + ",\n".join(rows) + "\n};\n"


def generate(output):
    output = Path(output)
    movie = output / "owned.mp4"
    run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i",
         "testsrc2=size=32x32:rate=3:duration=2", "-an", "-c:v", "libx264", "-g", "6", "-bf", "2", movie])
    info = json.loads(run(["ffprobe", "-v", "error", "-ignore_editlist", "1", "-show_packets", "-show_streams",
                          "-show_data", "-of", "json", movie]))
    stream = info["streams"][0]
    config = bytearray()
    for line in stream["extradata"].splitlines():
        if ":" in line:
            config.extend(bytes.fromhex(line.split(":", 1)[1].strip().split("  ")[0]))
    assert config[0] == 1
    width = (config[4] & 3) + 1
    pos, prefix = 6, bytearray()
    for count in (config[5] & 31, None):
        if count is None:
            count, pos = config[pos], pos+1
        for _ in range(count):
            size = int.from_bytes(config[pos:pos+2], "big")
            pos += 2
            assert size and pos+size <= len(config)
            prefix += b"\0\0\0\1" + config[pos:pos+size]
            pos += size
    raw_movie = movie.read_bytes()
    packets, timestamps = [], []
    for packet in info["packets"]:
        sample = raw_movie[int(packet["pos"]):int(packet["pos"])+int(packet["size"])]
        au, pos = bytearray(prefix if not packets else b""), 0
        while pos < len(sample):
            assert len(sample)-pos >= width
            size = int.from_bytes(sample[pos:pos+width], "big")
            pos += width
            assert size and size <= len(sample)-pos
            au += b"\0\0\0\1" + sample[pos:pos+size]
            pos += size
        packets.append(bytes(au))
        timestamps.append((packet["pts"], packet["dts"]))
    reference = run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-i", movie,
                     "-map", "0:v:0", "-fps_mode", "passthrough", "-pix_fmt", "yuv420p", "-f", "rawvideo", "-"])
    assert len(packets) == 6 and len(reference) == 6*1536 and stream["width"] == stream["height"] == 32
    rgba = bytearray()
    def clip(value):
        return max(0, min(255, int(value+0.5)))
    for frame in range(6):
        ref = reference[frame*1536:(frame+1)*1536]
        for y in range(32):
            for x in range(32):
                l = (ref[y*32+x]-16)*255/219
                u = (ref[1024+(y//2)*16+x//2]-128)*255/224
                v = (ref[1280+(y//2)*16+x//2]-128)*255/224
                rgba.extend((clip(l+1.402*v), clip(l-.114*1.772/.587*u-.299*1.402/.587*v), clip(l+1.772*u), 239))
    text = "/* Original generated testsrc2 data; no external media. */\n#define OWNED_FRAMES 6\n"
    text += emit_array("owned_yuv", reference) + emit_array("owned_rgba", rgba)
    for index, packet in enumerate(packets):
        text += emit_array(f"owned_packet_{index}", packet)
    text += "static const struct OwnedPacket {const unsigned char *data;unsigned size;uint64_t pts,dts;} owned_packets[]={\n"
    text += ",\n".join(f"{{owned_packet_{i},sizeof(owned_packet_{i}),UINT64_C({pts}),UINT64_C({dts})}}" for i, (pts, dts) in enumerate(timestamps))
    text += "\n};\nstatic const uint64_t owned_pts[]={" + ",".join(f"UINT64_C({pts})" for pts, _ in sorted(timestamps)) + "};\n"
    (output / "owned_fixture.h").write_text(text)
    manifest = {"origin": "Original FFmpeg testsrc2; no external media", "frames": 6, "width": 32, "height": 32,
                "ffmpeg": run(["ffmpeg", "-version"]).decode().splitlines()[0],
                "movie_sha256": hashlib.sha256(raw_movie).hexdigest(),
                "reference_yuv_sha256": hashlib.sha256(reference).hexdigest(),
                "reference_rgba_sha256": hashlib.sha256(rgba).hexdigest(),
                "packets_sha256": [hashlib.sha256(packet).hexdigest() for packet in packets],
                "rgba_reference": "Independent floating-point limited-range BT.601; channel tolerance 1"}
    (output / "fixture.json").write_text(json.dumps(manifest, indent=2)+"\n")
    return manifest
