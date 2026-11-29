import importlib.util
import contextlib
import io
import json
from pathlib import Path
import socket
import threading
import tempfile
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location('remote_stop', Path(__file__).parents[2]/'tools/remote-stop.py')
remote = importlib.util.module_from_spec(spec)
spec.loader.exec_module(remote)


class RemoteStopTests(unittest.TestCase):
    def test_invalid_metadata(self):
        valid = {'protocol': 1, 'port': 28772, 'nonce': '1234567890abcdef'*2}
        for invalid in [None, [], {}, {**valid, 'protocol': True}, {**valid, 'protocol': '1'}, {**valid, 'protocol': 1.0},
                        *({**valid, 'port': p} for p in [0, -1, 65536, True, '28772']),
                        *({**valid, 'nonce': n} for n in ['', '0'*31, '0'*33, 'A'*32, 'g'*32, 123])]:
            with self.assertRaises(ValueError):
                remote.build_request(invalid)
        port, data = remote.build_request(valid)
        self.assertEqual(port, 28772)
        self.assertEqual(len(data), 46)
        self.assertTrue(data.startswith(b'V2HOS-STOP/1 ') and data.endswith(b'\n'))

    def test_cli_rejection_does_not_print_token(self):
        secret = '1234567890abcdef'*2
        with tempfile.TemporaryDirectory() as directory:
            status = Path(directory)/'private.json'
            status.write_text(json.dumps({'protocol': 1, 'port': 0, 'nonce': secret}))
            errors = io.StringIO()
            with patch('sys.argv', ['remote-stop', '--host', '127.0.0.1', '--status-file', str(status)]), contextlib.redirect_stderr(errors):
                self.assertEqual(remote.main(), 1)
            self.assertNotIn(secret, errors.getvalue())

    def test_ack_is_not_closure(self):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as server:
            server.bind(('127.0.0.1', 0))
            server.settimeout(2)
            status = {'protocol': 1, 'port': server.getsockname()[1], 'nonce': 'a'*32}
            received = []

            def reply():
                packet, sender = server.recvfrom(100)
                received.append(packet)
                server.sendto(b'V2HOS-STOPPING/1\n', sender)

            thread = threading.Thread(target=reply)
            thread.start()
            result = remote.request_stop('127.0.0.1', status, attempts=1)
            thread.join(3)
            self.assertFalse(thread.is_alive())
            self.assertEqual(received, [remote.build_request(status)[1]])
            self.assertEqual(result, {'acknowledged': True, 'closure_verified': False})


if __name__ == '__main__':
    unittest.main()
