"""Compare the native host sample cursor to ffprobe on generated original media.

Optional integration check; requires ffmpeg/ffprobe with libx264 and AAC.
Build tests/host/mp4_samples.c with the usual host sanitizers and pass --binary.
No external media input. Artifacts and verification.json stay in --output.
"""
import argparse
from collections import defaultdict
import hashlib
import json
from pathlib import Path
import subprocess


def run(args):
    return subprocess.check_output([str(arg) for arg in args], text=True)


def verify(binary, path):
    output = run([binary, path])
    observed = defaultdict(list)
    for line in output.splitlines():
        if line.startswith("SAMPLE "):
            stream, index, offset, size, dts, pts, duration, sync = map(int, line.split()[1:])
            assert index == len(observed[stream]) + 1
            observed[stream].append((offset, size, dts, pts, duration, bool(sync)))
    expected = json.loads(run([
        "ffprobe", "-v", "error", "-ignore_editlist", "1", "-show_packets",
        "-show_data_hash", "sha256", "-of", "json", path]))["packets"]
    grouped = defaultdict(list)
    for packet in expected:
        grouped[packet["stream_index"]].append(packet)
    assert set(observed) == set(grouped), (path, "stream mismatch")
    raw = path.read_bytes()
    origins = {}
    for stream, packets in grouped.items():
        assert len(observed[stream]) == len(packets), (path, stream, "count mismatch")
        # Our API exposes stts DTS accumulated from zero. FFmpeg shifts DTS
        # backwards for negative ctts without shifting composition PTS:
        # https://ffmpeg.org/doxygen/8.0/mov_8c_source.html (dts_shift).
        # Record that origin explicitly; compare every delta and unshifted PTS.
        origins[str(stream)] = packets[0]["dts"]
        for index, (sample, packet) in enumerate(zip(observed[stream], packets)):
            expected_sample = (int(packet["pos"]), int(packet["size"]), packet["dts"] - packets[0]["dts"],
                               packet["pts"], packet["duration"], "K" in packet["flags"])
            assert sample == expected_sample, (path, stream, index, sample, expected_sample)
            offset, size = sample[:2]
            digest = hashlib.sha256(raw[offset:offset+size]).hexdigest()
            assert "SHA256:" + digest == packet["data_hash"], (path, stream, index, "payload mismatch")
    return {"file": path.name, "sha256": hashlib.sha256(raw).hexdigest(),
            "packets": {str(key): len(value) for key, value in observed.items()},
            "comparison": "offset,size,dts,pts,duration,sync,payload_sha256",
            "ffprobe_dts_origins": origins,
            "timeline": "media ticks; ffprobe ignore_editlist=1; DTS normalized to first DTS=0, PTS unchanged"}


def decoded_hashes(path, raw=False):
    text = run(["ffmpeg", "-hide_banner", "-loglevel", "error",
                *(["-f", "h264"] if raw else []), "-i", path,
                "-map", "0:v:0", "-an", "-fps_mode", "passthrough",
                "-pix_fmt", "yuv420p", "-f", "framemd5", "-"])
    # Timestamps differ for raw Annex B, which has no container edit timeline.
    return [(int(fields[-2]), fields[-1].strip()) for line in text.splitlines()
            if line and not line.startswith("#") for fields in [line.split(",")]]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--avc-binary", type=Path,
                        help="Optional tests/host/mp4_avc.c binary for decoded-frame equivalence")
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    results = []
    cases = {"ordinary": [], "faststart": ["-movflags", "+faststart"],
             "signed-ctts": ["-movflags", "+negative_cts_offsets"],
             "version1": ["-bf", "0", "-movie_timescale", "1000000000",
                          "-video_track_timescale", "1000000000"]}
    for name, options in cases.items():
        path = args.output / (name + ".mp4")
        run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y",
             "-f", "lavfi", "-i", "testsrc2=size=62x46:rate=6",
             "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=48000",
             "-t", "6" if name == "version1" else "2", "-c:v", "libx264",
             "-c:a", "aac", *options, path])
        result = verify(args.binary, path)
        if args.avc_binary:
            annexb = path.with_suffix(".h264")
            run([args.avc_binary, path, annexb])
            original, extracted = decoded_hashes(path), decoded_hashes(annexb, raw=True)
            assert original and original == extracted, (name, "decoded frames differ")
            assert len(set(original)) > 1, (name, "fixture must contain changing frames")
            result["decoded_frame_equivalence"] = {"frames": len(original),
                                                   "pixel_format": "yuv420p", "comparison": "frame sizes + MD5"}
        results.append(result)
    fragmented = args.output / "fragmented.mp4"
    run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-i",
         args.output / "ordinary.mp4", "-c", "copy", "-movflags",
         "empty_moov+frag_keyframe", fragmented])
    output = run([args.binary, fragmented])
    assert "MP4 fragmented sample tables: UNSUPPORTED" in output
    assert "SAMPLE " not in output
    results.append({"file": fragmented.name, "expected": "unsupported fragment iterator"})
    result = {"status": "PASS", "cases": results,
              "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
              "avc_binary_sha256": hashlib.sha256(args.avc_binary.read_bytes()).hexdigest() if args.avc_binary else None,
              "ffmpeg": run(["ffmpeg", "-version"]).splitlines()[0],
              "limitations": "Generated owned fixtures only; no guest ABI, decoder, edits, or hardware validation."}
    (args.output / "verification.json").write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
