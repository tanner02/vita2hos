"""Prepare UAM constant-folding instruction lifetime fixes."""
import argparse
import hashlib
from pathlib import Path


def prepare(source):
    source = source.replace('\r\n', '\n')
    if hashlib.sha256(source.encode()).hexdigest() != '2ecdc97ddd95af37a5b3e478de7ac92154b81ac142c9dfcdb98b1d11b10537a2':
        raise ValueError('UAM optimizer source changed; review constant-folding lifetimes before patching')
    for arguments in ['i->dType, i->getDef(0), i->getSrc(t), b, NULL',
                      'i->dType, i->getDef(0), i->getSrc(t), b, i->getSrc(2)']:
        before = '''         if (createMul(''' + arguments + ''')) {
            delete_Instruction(prog, i);
            deleted = true;
         }'''
        after = '''         if (createMul(''' + arguments + ''')) {
            delete_Instruction(prog, i);
            // createMul emits replacement instructions without updating newi.
            // Do not inspect the deleted original in the common epilogue.
            ++foldCount;
            return true;
         }'''
        if source.count(before) != 1:
            raise ValueError('Expected exactly one UAM constant-multiply folding branch')
        source = source.replace(before, after)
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
