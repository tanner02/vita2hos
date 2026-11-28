"""Build/test the real decoder bridge against a prepared FFmpeg 8.0.1 host build.

Requires FFmpeg built with h264 decoder and ASan/UBSan, plus original fixtures
from verify-mp4-samples-files.py. Does not fetch dependencies or touch the SDK.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("ffmpeg-source", "ffmpeg-build", "fixtures", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    repo = Path(__file__).resolve().parents[2]
    args.output.mkdir(parents=True, exist_ok=True)
    assert (args.ffmpeg_source / "RELEASE").read_text().strip() == "8.0.1"
    config = (args.ffmpeg_build / "ffbuild/config.mak").read_text()
    assert "-fsanitize=address,undefined" in config
    libraries = [args.ffmpeg_build / "libavcodec/libavcodec.a",
                 args.ffmpeg_build / "libavutil/libavutil.a"]
    binary = args.output / "avc_decoder"
    sources = [repo / "tests/host/avc_decoder.c", repo / "source/avc_decoder.c"]
    command = ["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
               "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer",
               "-I" + str(repo / "include"), "-I" + str(args.ffmpeg_build),
               "-I" + str(args.ffmpeg_source), *map(str, sources), *map(str, libraries),
               "-o", str(binary), "-lm", "-pthread"]
    subprocess.run(command, check=True)
    results = []
    for name in ("ordinary", "faststart", "signed-ctts", "version1"):
        source = args.fixtures / (name + ".mp4")
        decoded = args.output / (name + ".yuv")
        subprocess.run([str(binary), str(source), str(decoded)], check=True)
        reference = subprocess.check_output([
            "ffmpeg", "-hide_banner", "-loglevel", "error", "-i", str(source),
            "-map", "0:v:0", "-an", "-fps_mode", "passthrough", "-pix_fmt", "yuv420p",
            "-f", "rawvideo", "-"])
        assert decoded.read_bytes() == reference, (name, "decoded bytes differ")
        results.append({"file": source.name, "source_sha256": sha(source),
                        "decoded_bytes": len(reference), "decoded_sha256": sha(decoded),
                        "comparison": "all packed YUV420 bytes, direct host FFmpeg decode"})
    result = {"status": "PASS", "binary_sha256": sha(binary), "cases": results,
              "sources": {str(path.relative_to(repo)): sha(path) for path in sources},
              "libraries": {str(path): sha(path) for path in libraries},
              "limitations": "Host software decode only; no guest ABI, Switch execution, edits, or performance claim."}
    (args.output / "verification.json").write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
