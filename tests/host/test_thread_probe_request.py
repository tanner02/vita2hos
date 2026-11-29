import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location('request', Path(__file__).parents[2]/'tools/thread-probe-request.py')
request = importlib.util.module_from_spec(spec)
spec.loader.exec_module(request)


class Requests(unittest.TestCase):
    def status(self):
        return dict(protocol=1, epoch='0123456789abcdef', sequence='0000000000000000',
                    phase='ready', accepted=0, completed=0, limit=8)

    def test_literal_wire(self):
        raw = request.encode(self.status(), 0x01020304)
        self.assertEqual(raw.hex(), '563248544852310aefcdab896745230101000000000000000403020100000000')

    def test_rejections(self):
        for uid in (0, -1, 0x80000000, True):
            with self.assertRaises(ValueError):
                request.encode(self.status(), uid)
        for key, value in (('epoch', '0'*16), ('epoch', 'bad'), ('sequence', 'bad'),
                           ('phase', 'sampling'), ('phase', 'stopped'), ('phase', 'limit'),
                           ('accepted', 8), ('accepted', True), ('limit', 9), ('protocol', 2)):
            state = self.status()
            state[key] = value
            with self.assertRaises(ValueError):
                request.encode(state, 1)
        for seq in (0, -1, 2**64, True):
            with self.assertRaises(ValueError):
                request.encode(self.status(), 1, seq)
        state = self.status()
        state['sequence'] = 'ffffffffffffffff'
        with self.assertRaises(ValueError):
            request.encode(state, 1)


if __name__ == '__main__':
    unittest.main()
