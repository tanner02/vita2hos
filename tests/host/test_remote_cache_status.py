import importlib.util
import json
from pathlib import Path
import socket
import threading
import unittest

p = Path(__file__).resolve().parents[2] / 'tools/remote-cache-status.py'
s = importlib.util.spec_from_file_location('status', p)
m = importlib.util.module_from_spec(s)
s.loader.exec_module(m)


class StatusTests(unittest.TestCase):
    def store(self):
        return dict(phase=0, scan_entries=0, owned_entries=0, error=0)

    def reply(self):
        return dict(protocol=1, kind='cache', busy=False, active=True, accepting=True,
                    **{k: 0 for k in m.COUNTERS}, uam_store=self.store(), gxp_store=self.store())

    def test_values_and_busy(self):
        v = self.reply();v['enqueued'] = 2**64-1
        self.assertEqual(m.parse_reply(json.dumps(v).encode()), v)
        busy = dict(protocol=1, kind='cache', busy=True,
                    uam_store=self.store(), gxp_store=self.store())
        self.assertEqual(m.parse_reply(json.dumps(busy).encode()), busy)
        malformed_busy=busy|dict(forced_attempts=True)
        with self.assertRaises(ValueError):m.parse_reply(json.dumps(malformed_busy).encode())

    def test_maximum_reply_fits_server_buffer(self):
        v = self.reply()|dict(active=False, accepting=False)
        for key in m.COUNTERS:
            v[key] = 2**32-1 if key in ('start_result', 'wait_result', 'foreground_calls') else 2**64-1
        for key in m.OPTIONAL_COUNTERS:v[key] = 2**64-1
        v['writer_cpu'] = dict(sampled=False,current=2**32-1,preferred=-(2**31),
                               affinity=2**64-1,allowed=2**64-1,
                               affinity_result=2**32-1,allowed_result=2**32-1,set_result=2**32-1)
        for name in ('uam_store', 'gxp_store'):
            v[name] = dict(phase=12, scan_entries=2**32-1, owned_entries=2**32-1, error=2**32-1)
        raw = json.dumps(v, separators=(',', ':')).encode() + b'\n'
        self.assertLess(len(raw), 1024)
        self.assertEqual(m.parse_reply(raw), v)

    def test_invalid(self):
        for key, bad in [('protocol', True), ('busy', 1), ('kind', 'other'),
                         ('active', 0), ('enqueued', True), ('enqueued', -1),
                         ('enqueued', 2**64), ('start_result', 2**32), ('quiet_ns', 1.5),
                         ('backend_write_ns', True), ('backend_write_max_ns', -1),
                         ('forced_attempts', 2**64),
                         ('writer_cpu', {'sampled': 1})]:
            v = self.reply();v[key] = bad
            with self.subTest(key=key, bad=bad), self.assertRaises(ValueError):
                m.parse_reply(json.dumps(v).encode())
        for store, key, bad in [('uam_store', 'phase', True), ('uam_store', 'phase', 13),
                                 ('gxp_store', 'scan_entries', True), ('gxp_store', 'owned_entries', 2**32),
                                 ('gxp_store', 'error', 2**32)]:
            v = self.reply();v[store][key] = bad
            with self.subTest(store=store, key=key, bad=bad), self.assertRaises(ValueError):
                m.parse_reply(json.dumps(v).encode())
        for store in ('uam_store', 'gxp_store'):
            v = dict(protocol=1, kind='cache', busy=True,
                     uam_store=self.store(), gxp_store=self.store())
            v[store] = {'phase': 0, 'scan_entries': 0, 'owned_entries': 0, 'error': True}
            with self.subTest(busy_store=store), self.assertRaises(ValueError):
                m.parse_reply(json.dumps(v).encode())
        v = self.reply();del v['jobs']
        for raw in [b'', b'x'*1025, b'[]', b'null', b'{', json.dumps(v).encode()]:
            with self.assertRaises(ValueError):m.parse_reply(raw)

    def test_optional_metrics_are_backward_compatible(self):
        old=self.reply()
        self.assertNotIn('backend_write_ns',m.parse_reply(json.dumps(old).encode()))
        current=old|dict(backend_write_ns=12,backend_write_max_ns=8,forced_attempts=3)
        self.assertEqual(m.parse_reply(json.dumps(current).encode())['forced_attempts'],3)

    def test_writer_cpu_is_optional_strict_and_busy_safe(self):
        old=self.reply()
        self.assertNotIn('writer_cpu',m.parse_reply(json.dumps(old).encode()))
        cpu=dict(sampled=False,current=0,preferred=-1,affinity=0,allowed=0,
                 affinity_result=0,allowed_result=0)
        current=old|dict(writer_cpu=cpu)
        self.assertEqual(m.parse_reply(json.dumps(current).encode())['writer_cpu'],cpu)
        current_set=old|dict(writer_cpu=cpu|dict(set_result=9))
        self.assertEqual(m.parse_reply(json.dumps(current_set).encode())['writer_cpu']['set_result'],9)
        for bad in [dict(cpu,preferred=2**31),dict(cpu,affinity=2**64),
                    dict(cpu,current=True),dict(cpu,allowed_result=-1),
                    dict(cpu,set_result=2**32),
                    {k:v for k,v in cpu.items() if k!='affinity'}]:
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                m.parse_reply(json.dumps(old|dict(writer_cpu=bad)).encode())
        busy=dict(protocol=1,kind='cache',busy=True,
                  uam_store=self.store(),gxp_store=self.store(),
                  writer_cpu=dict(cpu,sampled=1))
        with self.assertRaises(ValueError):m.parse_reply(json.dumps(busy).encode())

    def test_bounded_udp_exchange(self):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as server:
            server.bind(('127.0.0.1', 0));server.settimeout(2)
            endpoint = dict(protocol=1, port=server.getsockname()[1], nonce='a'*32)
            errors = []
            def respond():
                try:
                    packet, peer = server.recvfrom(128)
                    self.assertEqual(packet, b'V2HOS-STATUS/1 '+b'a'*32+b'\n')
                    server.sendto(json.dumps(self.reply()).encode(), peer)
                except BaseException as e:errors.append(e)
            t = threading.Thread(target=respond);t.start()
            self.assertEqual(m.request_status('127.0.0.1', endpoint, 1), self.reply())
            t.join(3);self.assertFalse(t.is_alive());self.assertEqual(errors, [])


if __name__ == '__main__':unittest.main()
