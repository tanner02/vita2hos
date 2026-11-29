"""Request a native vita2hos stop using freshly retrieved control metadata."""
import argparse
import json
from pathlib import Path
import re
import socket
import sys


def build_request(status):
    if not isinstance(status, dict) or type(status.get('protocol')) is not int or status['protocol'] != 1:
        raise ValueError('Unsupported control protocol')
    port = status.get('port')
    if type(port) is not int or not 1 <= port <= 65535:
        raise ValueError('Invalid control port')
    nonce = status.get('nonce')
    if not isinstance(nonce, str) or not re.fullmatch('[0-9a-f]{32}', nonce):
        raise ValueError('Invalid control token')
    return port, ('V2HOS-STOP/1 ' + nonce + '\n').encode('ascii')


def request_stop(host, status, timeout=2.0, attempts=3):
    port, packet = build_request(status)
    if not 0.1 <= timeout <= 10 or type(attempts) is not int or not 1 <= attempts <= 3:
        raise ValueError('Invalid request bounds')
    acknowledged = False
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as connection:
        connection.settimeout(timeout)
        connection.connect((host, port))
        for _ in range(attempts):
            connection.send(packet)
            try:
                if connection.recv(64) == b'V2HOS-STOPPING/1\n':
                    acknowledged = True
                    break
            except (socket.timeout, ConnectionRefusedError):
                pass
    return {'acknowledged': acknowledged, 'closure_verified': False}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--host', required=True, help='Switch IP address or hostname')
    parser.add_argument('--status-file', required=True, type=Path,
                        help='Fresh /vita2hos/host-control.json retrieved through authenticated SD access')
    parser.add_argument('--timeout', type=float, default=2.0)
    args = parser.parse_args()
    try:
        result = request_stop(args.host, json.loads(args.status_file.read_text()), args.timeout)
    except (OSError, ValueError):
        print('Control request failed; check connection and retrieve fresh control metadata.', file=sys.stderr)
        return 1
    print(json.dumps(result))
    return 0 if result['acknowledged'] else 1


if __name__ == '__main__':
    sys.exit(main())
