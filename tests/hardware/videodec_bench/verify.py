"""Check report contents; native identity/freshness/closure need external proof."""
import json
from pathlib import Path
import re
import sys


def verify(raw):
    lines = raw.splitlines()
    assert len(lines) == 6 and lines[0] == 'videodec-bench-v1'
    metrics = []
    for line in lines[1:5]:
        assert re.fullmatch(r'METRIC(?: [0-9a-f]{16}){7}', line), line
        fmt, replay, frames, api, maximum, validation, wall = [int(v, 16) for v in line.split()[1:]]
        assert frames == 30 and api >= maximum > 0 and validation > 0 and wall >= api+validation
        metrics.append({'format': fmt, 'replay': replay, 'frames': frames, 'api_us': api,
                        'max_call_us': maximum, 'validation_us': validation, 'wall_us': wall,
                        'api_mean_frame_us': api/frames, 'api_throughput_fps': frames*1000000/api})
    assert [(m['format'], m['replay']) for m in metrics] == [(16, 0), (16, 1), (0, 0), (0, 1)]
    assert lines[-1] == 'PASS 0000000000000004 0000000000000000 0000000000000001'
    return {'status': 'PASS', 'width': 960, 'height': 544, 'metrics': metrics,
            'hardware_execution': 'not established by report contents alone',
            'limitations': 'Owned one-second high-profile fixture, two replays; API throughput excludes validation, no rendering/audio or gameplay FPS claim'}


if __name__ == '__main__':
    print(json.dumps(verify(Path(sys.argv[1]).read_text()), indent=2))
