"""Execute the owned ARM32 getter and setter SVC bridges with Unicorn.

Build an object from source/native_context_svc.s with the SDK A32 assembler,
or use the linked ARM32 ELF, then run with --bridge-object and the extracted
libnx32 svc32.o. The getter is also compared against the SDK's extracted stub.
"""
import argparse
from pathlib import Path
import struct
import sys
import unittest

try:
    from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM
    from elftools.elf.elffile import ELFFile
    from unicorn import Uc, UC_ARCH_ARM, UC_HOOK_CODE, UC_HOOK_INTR, UC_MODE_ARM
    from unicorn.arm_const import (UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0,
        UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_R4,
        UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R7, UC_ARM_REG_R8,
        UC_ARM_REG_R9, UC_ARM_REG_R10, UC_ARM_REG_R11, UC_ARM_REG_SP)
    IMPORT_ERROR = None
except ImportError as error:
    IMPORT_ERROR = error

CODE = 0x00100000
STACK = 0x00200000
STACK_TOP = STACK + 0x8000
OUTPUT = 0x00300000
RETURN = 0x00400000
HANDLE = 0x13572468
PREFERRED = 2
AFFINITY = 0xA1B2C3D411223344
RESULT_FAIL = 0xD401
SET_PREFERRED = -1
REGISTERS = (() if IMPORT_ERROR else
             (UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R7,
              UC_ARM_REG_R8, UC_ARM_REG_R9, UC_ARM_REG_R10, UC_ARM_REG_R11))
SEEDS = tuple(0x44000000 + i * 0x101 for i in range(len(REGISTERS)))
BRIDGE_OBJECT = None
VENDOR_OBJECT = None


def load_function(path, name):
    with Path(path).open('rb') as stream:
        elf = ELFFile(stream)
        if elf.elfclass != 32 or not elf.little_endian or elf.header['e_machine'] != 'EM_ARM':
            raise ValueError(f'{path}: expected little-endian ARM32 ELF')
        table = next(section for section in elf.iter_sections()
                     if section.header['sh_type'] == 'SHT_SYMTAB')
        symbols = table.get_symbol_by_name(name)
        if not symbols:
            raise ValueError(f'{path}: missing function symbol {name}')
        symbol = symbols[0]
        section = elf.get_section(symbol['st_shndx'])
        start = symbol['st_value'] - section['sh_addr']
        size = symbol['st_size']
        data = section.data()
        if start < 0 or start > len(data):
            raise ValueError(f'{path}: invalid section offset for {name}')
        if not size:
            # Some prebuilt libnx archive objects use one function per
            # .text.<symbol> section but omit ELF st_size.
            size = len(data) - start
        if not size or start + size > len(data):
            raise ValueError(f'{path}: invalid function extent for {name}')
        return data[start:start + size]


def execute(code, service_result=0, setter=False):
    svc_number = 0xf if setter else 0xe
    instructions = list(Cs(CS_ARCH_ARM, CS_MODE_ARM).disasm(code, CODE))
    svc_operands = (f'#{svc_number:#x}', f'#{svc_number}')
    if not any(i.mnemonic == 'svc' and i.op_str.lower() in svc_operands for i in instructions):
        raise AssertionError(f'function does not contain svc {svc_number:#x}')

    machine = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    machine.mem_map(CODE, 0x1000)
    machine.mem_write(CODE, code)
    machine.mem_map(STACK, 0x10000)
    machine.mem_map(OUTPUT, 0x1000)
    machine.mem_map(RETURN, 0x1000)
    machine.mem_write(OUTPUT, struct.pack('<II', 0xDEADBEEF, 0xDEADBEEF))
    machine.mem_write(OUTPUT + 0x100, struct.pack('<Q', 0xDEADBEEFDEADBEEF))
    machine.reg_write(UC_ARM_REG_R0, HANDLE if setter else OUTPUT)
    machine.reg_write(UC_ARM_REG_R1, SET_PREFERRED & 0xFFFFFFFF if setter else OUTPUT + 0x100)
    machine.reg_write(UC_ARM_REG_R2, AFFINITY & 0xFFFFFFFF if setter else HANDLE)
    machine.reg_write(UC_ARM_REG_R3, AFFINITY >> 32 if setter else 0x33333333)
    machine.reg_write(UC_ARM_REG_SP, STACK_TOP)
    machine.reg_write(UC_ARM_REG_LR, RETURN)
    for register, value in zip(REGISTERS, SEEDS):
        machine.reg_write(register, value)

    state = {'svc_count': 0, 'handle': None, 'input_pointers': None,
             'entry_sp': None, 'returned': False}

    def interrupt(uc, number, _):
        if number != 2:
            return
        state['svc_count'] += 1
        state['svc_number'] = svc_number
        state['handle'] = uc.reg_read(UC_ARM_REG_R0 if setter else UC_ARM_REG_R2)
        state['input_pointers'] = ((uc.reg_read(UC_ARM_REG_R0), uc.reg_read(UC_ARM_REG_R1),
                                    uc.reg_read(UC_ARM_REG_R2), uc.reg_read(UC_ARM_REG_R3)) if setter else
                                   (uc.reg_read(UC_ARM_REG_R0), uc.reg_read(UC_ARM_REG_R1)))
        state['entry_sp'] = uc.reg_read(UC_ARM_REG_SP)
        uc.reg_write(UC_ARM_REG_R0, service_result)
        if not setter:
            uc.reg_write(UC_ARM_REG_R1, PREFERRED)
            uc.reg_write(UC_ARM_REG_R2, AFFINITY & 0xFFFFFFFF)
            uc.reg_write(UC_ARM_REG_R3, AFFINITY >> 32)

    def stop_at_return(uc, address, _size, _user):
        if address == RETURN:
            state['returned'] = True
            uc.emu_stop()

    machine.hook_add(UC_HOOK_INTR, interrupt)
    machine.hook_add(UC_HOOK_CODE, stop_at_return)
    machine.emu_start(CODE, RETURN + 4, count=1000)
    state['sp'] = machine.reg_read(UC_ARM_REG_SP)
    state['lr'] = machine.reg_read(UC_ARM_REG_LR)
    state['saved'] = tuple(machine.reg_read(register) for register in REGISTERS)
    state['result'] = machine.reg_read(UC_ARM_REG_R0)
    state['preferred'] = struct.unpack('<I', machine.mem_read(OUTPUT, 4))[0]
    state['affinity'] = struct.unpack('<Q', machine.mem_read(OUTPUT + 0x100, 8))[0]
    return state


class NativeSvcAbiTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if IMPORT_ERROR:
            raise unittest.SkipTest(f'optional Unicorn/Capstone/pyelftools dependencies unavailable: {IMPORT_ERROR}')
        if BRIDGE_OBJECT is None or VENDOR_OBJECT is None:
            raise unittest.SkipTest('pass --bridge-object and --vendor-object to run machine-code checks')
        cls.bridge = load_function(BRIDGE_OBJECT, 'v2h_native_get_thread_core_mask')
        cls.setter = load_function(BRIDGE_OBJECT, 'v2h_native_set_thread_core_mask')
        cls.vendor = load_function(VENDOR_OBJECT, 'svcGetThreadCoreMask')

    def assert_preserved_abi(self, state):
        self.assertEqual(state['svc_count'], 1)
        self.assertEqual(state['handle'], HANDLE)
        self.assertEqual(state['input_pointers'], (OUTPUT, OUTPUT + 0x100))
        self.assertEqual(state['entry_sp'] % 8, 0)
        self.assertTrue(state['returned'])
        self.assertEqual(state['sp'], STACK_TOP)
        self.assertEqual(state['lr'], RETURN)
        self.assertEqual(state['saved'], SEEDS)

    def test_project_bridge_success_marshals_64_bit_mask(self):
        state = execute(self.bridge)
        self.assert_preserved_abi(state)
        self.assertEqual(state['result'], 0)
        self.assertEqual(state['preferred'], PREFERRED)
        self.assertEqual(state['affinity'], AFFINITY)

    def test_project_bridge_failure_preserves_outputs(self):
        state = execute(self.bridge, RESULT_FAIL)
        self.assert_preserved_abi(state)
        self.assertEqual(state['result'], RESULT_FAIL)
        self.assertEqual(state['preferred'], 0xDEADBEEF)
        self.assertEqual(state['affinity'], 0xDEADBEEFDEADBEEF)

    def test_vendor_stub_violates_observed_calling_convention(self):
        state = execute(self.vendor)
        compliant = (state['svc_count'] == 1 and state['handle'] == HANDLE and
                     state['input_pointers'] == (OUTPUT, OUTPUT + 0x100) and
                     state['returned'] and state['sp'] == STACK_TOP and
                     state['lr'] == RETURN and state['saved'] == SEEDS and
                     state['result'] == 0 and state['preferred'] == PREFERRED and
                     state['affinity'] == AFFINITY)
        self.assertFalse(compliant, 'extracted vendor stub unexpectedly passed ABI checks')
        self.assertEqual(state['sp'], STACK_TOP - 4)
        self.assertEqual(state['entry_sp'] % 8, 4)
        self.assertEqual(state['saved'][0], OUTPUT + 0x100)

    def assert_setter_abi(self, state):
        self.assertEqual(state['svc_count'], 1)
        self.assertEqual(state['svc_number'], 0xf)
        self.assertEqual(state['handle'], HANDLE)
        self.assertEqual(state['input_pointers'],
                         (HANDLE, SET_PREFERRED & 0xFFFFFFFF,
                          AFFINITY & 0xFFFFFFFF, AFFINITY >> 32))
        self.assertEqual(state['entry_sp'] % 8, 0)
        self.assertTrue(state['returned'])
        self.assertEqual(state['sp'], STACK_TOP)
        self.assertEqual(state['lr'], RETURN)
        self.assertEqual(state['saved'], SEEDS)

    def test_project_setter_bridge_passes_full_64_bit_mask_and_preserves_abi(self):
        state = execute(self.setter, setter=True)
        self.assert_setter_abi(state)
        self.assertEqual(state['result'], 0)

    def test_project_setter_bridge_returns_failure_without_corrupting_abi(self):
        state = execute(self.setter, RESULT_FAIL, setter=True)
        self.assert_setter_abi(state)
        self.assertEqual(state['result'], RESULT_FAIL)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--bridge-object', required=True, type=Path)
    parser.add_argument('--vendor-object', required=True, type=Path)
    ARGS, remaining = parser.parse_known_args()
    BRIDGE_OBJECT, VENDOR_OBJECT = ARGS.bridge_object, ARGS.vendor_object
    sys.argv = [sys.argv[0], *remaining]
    unittest.main()
