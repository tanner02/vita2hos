"""Remove desktop framebuffer state from UAM's native-coordinate operations."""
import argparse
import hashlib
from pathlib import Path


def prepare(source):
    source = source.replace('\r\n', '\n')
    if hashlib.sha256(source.encode()).hexdigest() != 'b8a04109ed11a6c2157442b5a4e83944452a68f2c113690222c0ad53ddb9fbe0':
        raise ValueError('UAM TGSI source changed; review native coordinate semantics before patching')
    start = source.index('   case ir_unop_dFdy:\n')
    end = source.index('   case ir_unop_frexp_sig:', start)
    source = source[:start] + '''   case ir_unop_dFdy:
   case ir_unop_dFdy_coarse:
   case ir_unop_dFdy_fine:
      // UAM uses native upper-left coordinates, with no desktop framebuffer
      // state updater. Its unresolved Y-transform constant otherwise reads
      // as zero and erases every vertical derivative.
      emit_asm(ir, ir->operation == ir_unop_dFdy_fine ?
           TGSI_OPCODE_DDY_FINE : TGSI_OPCODE_DDY, result_dst, op[0]);
      break;

''' + source[end:]
    start = source.index('   case ir_binop_interpolate_at_offset: {\n')
    end = source.index('   case ir_binop_interpolate_at_sample:', start)
    source = source[:start] + '''   case ir_binop_interpolate_at_offset:
      // Offset coordinates follow the same native convention as derivatives.
      emit_asm(ir, TGSI_OPCODE_INTERP_OFFSET, result_dst, op[0], op[1]);
      break;
''' + source[end:]
    return source


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    patched = prepare(args.source.read_text())
    args.output.parent.mkdir(parents=True, exist_ok=True)
    if not args.output.exists() or args.output.read_text() != patched:
        args.output.write_text(patched)


if __name__ == '__main__':
    main()
