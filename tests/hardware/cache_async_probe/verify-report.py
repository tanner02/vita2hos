"""Verify owned asynchronous shader cache A/B report; freshness is separate."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import statistics

PAIRS, BATCH, SOURCE, BINARY = 6, 4, 16716, 5888


def identity(epoch, pair, mode, item, kind="gxp"):
    prefix = f"v2h-{kind}-async-probe-v1:{epoch:016x}:{pair}:{mode}:{item}:".encode()
    return prefix + bytes(97 + (i * 13 + item) % 26 for i in range(len(prefix), SOURCE))


def expected_path(epoch, pair, mode, item, kind="gxp"):
    directory = "shader-cache" if kind == "uam" else "gxp-cache"
    return f"/vita2hos/{directory}/00000000-" + hashlib.sha1(identity(epoch, pair, mode, item, kind)).hexdigest() + ".vsc"


def verify(raw, kind="gxp"):
    if kind not in ("gxp", "uam"):
        raise ValueError("Unknown cache kind")
    text = raw.decode("ascii")
    if "\r" in text or not text.endswith("\n"):
        raise ValueError("Expected complete LF report")
    lines = text[:-1].split("\n")
    if not lines or lines.pop(0) != f"{kind}-async-probe-v1 pairs={PAIRS} batch={BATCH} source={SOURCE} binary={BINARY}":
        raise ValueError("Wrong report header")
    if not lines or not re.fullmatch(r"EPOCH [0-9a-f]{16}", lines[0]):
        raise ValueError("Missing epoch")
    epoch = int(lines.pop(0).split()[1], 16)
    index = 0

    def key(pair, mode, item):
        nonlocal index
        expected = f"KEY {index} {expected_path(epoch, pair, mode, item, kind)}"
        if not lines or lines.pop(0) != expected:
            raise ValueError("Wrong, missing or reordered owned key")
        index += 1

    key(99, 0, 0)
    if not lines or lines.pop(0) != "WARM readbacks=1":
        raise ValueError("Missing warm-up readback")
    rows = []
    last_tick = epoch
    for pair in range(PAIRS):
        for turn in range(2):
            for item in range(BATCH):
                key(pair, (pair + turn) & 1, item)
            if (pair + turn) & 1:
                active = re.fullmatch(rf"ACTIVE pair={pair} jobs=([0-4]) active=([01]) tick=([0-9a-f]{{16}})", lines.pop(0) if lines else "")
                if not active:
                    raise ValueError("Missing activity snapshot")
                jobs, busy = map(int, active.groups()[:2])
                tick = int(active[3], 16)
                if busy > jobs or tick < last_tick:
                    raise ValueError("Invalid activity snapshot")
                last_tick = tick
        pattern = rf"PAIR {pair} sync_us=([0-9]+) enqueue_us=([0-9]+) async_complete_us=([0-9]+) pending_hits=([0-9]+) disk_readbacks=8"
        match = re.fullmatch(pattern, lines.pop(0) if lines else "")
        if not match:
            raise ValueError("Missing or malformed pair")
        sync, enqueue, complete, hits = map(int, match.groups())
        if min(sync, enqueue) <= 0 or complete < enqueue or hits > 1:
            raise ValueError("Invalid timing or pending-hit count")
        rows.append({"sync_us": sync, "enqueue_us": enqueue, "async_complete_us": complete, "pending_hits": hits})
    if index != 49 or lines != ["PASS complete pairs=6 disk_readbacks=49 pending_checks=6 cleanup=1"]:
        raise ValueError("Incomplete, failed or trailing report")
    sync = statistics.median(row["sync_us"] for row in rows)
    enqueue = statistics.median(row["enqueue_us"] for row in rows)
    return {"status": "PASS", "cache_kind": kind, "pairs": PAIRS, "files_per_batch": BATCH, "disk_readbacks": 49,
            "source_bytes": SOURCE, "binary_bytes": BINARY,
            "median_sync_us": sync, "median_enqueue_us": enqueue,
            "median_async_complete_us": statistics.median(row["async_complete_us"] for row in rows),
            "submission_time_reduction_percent": round(100 * (1 - enqueue / sync), 2),
            "pending_hits": sum(row["pending_hits"] for row in rows), "rows": rows,
            "scope": "Persistence submission and full-completion wall time; completion includes an activity report/pending-read check; no shader execution or FPS measurement"}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    parser.add_argument("--kind", choices=("gxp", "uam"), default="gxp")
    args = parser.parse_args()
    print(json.dumps(verify(args.report.read_bytes(), args.kind), indent=2))
