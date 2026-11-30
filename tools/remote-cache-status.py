"""Read authenticated native cache counters without stopping the title."""
import argparse
import importlib.util
import json
from pathlib import Path
import socket
import sys

spec = importlib.util.spec_from_file_location('native_stop', Path(__file__).with_name('remote-stop.py'))
native_stop = importlib.util.module_from_spec(spec)
spec.loader.exec_module(native_stop)
COUNTERS = ('enqueued', 'completed', 'discarded', 'deduplicated', 'pending_hits',
            'disk_reads', 'bytes', 'peak_bytes', 'jobs', 'start_result', 'wait_result',
            'foreground_calls', 'quiet_ns')
OPTIONAL_COUNTERS = ('backend_write_ns', 'backend_write_max_ns', 'forced_attempts')
WRITER_CPU_FIELDS = ('sampled', 'current', 'preferred', 'affinity', 'allowed',
                     'affinity_result', 'allowed_result')
OPTIONAL_WRITER_CPU_FIELDS = ('set_result',)
STORE_FIELDS = ('phase', 'scan_entries', 'owned_entries', 'error')


def validate_store(value):
    if not isinstance(value, dict):
        raise ValueError('Invalid cache store diagnostics')
    if any(type(value.get(k)) is not int or not 0 <= value[k] < 2**32 for k in STORE_FIELDS):
        raise ValueError('Invalid cache store counter')
    if value['phase'] > 12:
        raise ValueError('Invalid cache store phase')
    return {k: value[k] for k in STORE_FIELDS}


def validate_writer_cpu(value):
    if not isinstance(value, dict) or any(k not in value for k in WRITER_CPU_FIELDS):
        raise ValueError('Invalid writer CPU diagnostics')
    if type(value['sampled']) is not bool:
        raise ValueError('Invalid writer CPU sample state')
    for key in ('current', 'affinity_result', 'allowed_result'):
        if type(value[key]) is not int or not 0 <= value[key] < 2**32:
            raise ValueError('Invalid writer CPU counter')
    if 'set_result' in value and (type(value['set_result']) is not int or
                                  not 0 <= value['set_result'] < 2**32):
        raise ValueError('Invalid writer CPU setter result')
    if type(value['preferred']) is not int or not -(2**31) <= value['preferred'] < 2**31:
        raise ValueError('Invalid preferred CPU')
    for key in ('affinity', 'allowed'):
        if type(value[key]) is not int or not 0 <= value[key] < 2**64:
            raise ValueError('Invalid writer CPU mask')
    return {k: value[k] for k in WRITER_CPU_FIELDS + OPTIONAL_WRITER_CPU_FIELDS if k in value}


def build_request(status):
    port, packet = native_stop.build_request(status)
    return port, packet.replace(b'V2HOS-STOP/1 ', b'V2HOS-STATUS/1 ', 1)


def parse_reply(raw):
    if not 1 <= len(raw) <= 1024:
        raise ValueError('Invalid cache reply extent')
    reply = json.loads(raw)
    if (not isinstance(reply, dict) or type(reply.get('protocol')) is not int or
            reply['protocol'] != 1 or reply.get('kind') != 'cache' or
            type(reply.get('busy')) is not bool):
        raise ValueError('Invalid cache reply')
    stores = {name: validate_store(reply.get(name)) for name in ('uam_store', 'gxp_store')}
    result = {'protocol': reply['protocol'], 'kind': reply['kind'], 'busy': reply['busy'], **stores}
    for key in OPTIONAL_COUNTERS:
        if key in reply:
            if type(reply[key]) is not int or not 0 <= reply[key] < 2**64:
                raise ValueError('Invalid optional cache counter')
            result[key] = reply[key]
    if 'writer_cpu' in reply:
        result['writer_cpu'] = validate_writer_cpu(reply['writer_cpu'])
    if not reply['busy']:
        if any(type(reply.get(k)) is not int or not 0 <= reply[k] < 2**64 for k in COUNTERS):
            raise ValueError('Invalid cache counter')
        if any(type(reply.get(k)) is not bool for k in ('active', 'accepting')):
            raise ValueError('Invalid cache state')
        if any(reply[k] >= 2**32 for k in ('start_result', 'wait_result', 'foreground_calls')):
            raise ValueError('Invalid native counter width')
        result.update({k: reply[k] for k in (*COUNTERS, 'active', 'accepting')})
    return result


def request_status(host, status, timeout=2.0):
    if not 0.1 <= timeout <= 10:
        raise ValueError('Invalid request timeout')
    port, packet = build_request(status)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as connection:
        connection.settimeout(timeout)
        connection.connect((host, port))
        connection.send(packet)
        return parse_reply(connection.recv(1024))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--host', required=True)
    parser.add_argument('--status-file', type=Path, required=True)
    parser.add_argument('--timeout', type=float, default=2.0)
    args = parser.parse_args()
    try:
        print(json.dumps(request_status(args.host, json.loads(args.status_file.read_text()), args.timeout)))
    except (OSError, ValueError):
        print('Cache status unavailable; retrieve fresh native control metadata.', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
