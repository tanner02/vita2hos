"""Synthetic acceptance/rejection cases; these are not hardware execution."""
import copy
import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location('verifier', Path(__file__).with_name('verify-report.py'))
v = importlib.util.module_from_spec(spec)
spec.loader.exec_module(v)
REPORT = '''thread-request-fixture-v1
PASS create_one 0x00000001
PASS start_one 0x00000000
PASS create_two 0x00000002
PASS start_two 0x00000000
WORKER one uid=0x00000001 spin=0x90000000
WORKER two uid=0x00000002 spin=0x90000100
PASS sampling_window 0x00000000
PASS wait_one 0x00000000
PASS wait_two 0x00000000
PASS delete_one 0x00000000
PASS delete_two 0x00000000
PASS progress_one 0x00000001
PASS progress_two 0xffffffff
PASS cleanup 0x00000000
PASS complete 0x00000000
'''
MANIFEST = {'spin_symbols': {'spin_one': {'size': 52}, 'spin_two': {'size': 52}}}

def samples():
    lines = ['thread-probe-v2 epoch=0000000000001234']
    for seq, uid, base in [(1, 1, 0x90000000), (2, 2, 0x90000100)]:
        for index in range(3):
            lines.append(f'THREAD_CONTEXT_SAMPLE epoch=0000000000001234 sequence={seq:016x}'
                         f' uid=0x{uid:08x} index={index} lookup=0 pause=0x00000000'
                         ' read=0x00000000 resume=0x00000000 paused=1 resumed=1 guards=1 isa32=1'
                         f' pc=0x{base+index*4:016x} sp=0x0000000091000000 lr=0x0000000000000000'
                         ' fp=0x0000000000000000 psr=0x00000000')
    return '\n'.join(lines)+'\n'

class VerifyTests(unittest.TestCase):
    def setUp(self):
        self.workers = v.verify_report(REPORT)
    def test_valid(self):
        self.assertEqual(v.verify_samples(samples(), self.workers, MANIFEST), '0000000000001234')
    def test_report_rejects_incomplete_extra_fail_duplicate_unaligned(self):
        for bad in [REPORT.rsplit('PASS complete', 1)[0], REPORT+'extra\n',
                    REPORT.replace('PASS wait_two', 'FAIL wait_two'),
                    REPORT.replace('uid=0x00000002', 'uid=0x00000001'),
                    REPORT.replace('spin=0x90000100', 'spin=0x90000101'),
                    REPORT.replace('uid=0x00000001', 'uid=0x80000001')]:
            with self.subTest(bad=bad), self.assertRaises(AssertionError): v.verify_report(bad)
    def test_native_rejects_failure_flags_uid_sequence_index_epoch_and_counts(self):
        for old, new in [('lookup=0', 'lookup=-1'), ('resume=0x00000000', 'resume=0x00000001'),
                         ('paused=1', 'paused=0'), ('resumed=1', 'resumed=0'),
                         ('guards=1', 'guards=0'), ('isa32=1', 'isa32=0'),
                         ('uid=0x00000002', 'uid=0x00000001'),
                         ('sequence=0000000000000002', 'sequence=0000000000000003'),
                         ('index=1', 'index=0'),
                         ('epoch=0000000000001234 sequence=', 'epoch=0000000000005678 sequence=')]:
            with self.subTest(old=old), self.assertRaises(AssertionError):
                v.verify_samples(samples().replace(old, new, 1), self.workers, MANIFEST)
        for bad in ['\n'.join(samples().splitlines()[:-1]), samples()+samples().splitlines()[-1]+'\n']:
            with self.assertRaises(AssertionError): v.verify_samples(bad, self.workers, MANIFEST)
    def test_native_dynamic_half_open_pc_range(self):
        for pc in [0x8ffffffc, 0x90000034, 0x81000078]:
            with self.subTest(pc=pc), self.assertRaises(AssertionError):
                v.verify_samples(samples().replace('pc=0x0000000090000000', f'pc=0x{pc:016x}', 1), self.workers, MANIFEST)
        v.verify_samples(samples().replace('pc=0x0000000090000000', 'pc=0x0000000090000030', 1), self.workers, MANIFEST)
    def test_bad_symbol_ranges(self):
        for size in [0, -1, '52', 0x80000000]:
            manifest = copy.deepcopy(MANIFEST)
            manifest['spin_symbols']['spin_one']['size'] = size
            with self.subTest(size=size), self.assertRaises(AssertionError):
                v.verify_samples(samples(), self.workers, manifest)

if __name__ == '__main__': unittest.main()
