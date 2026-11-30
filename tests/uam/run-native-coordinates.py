"""Check standalone coordinate operations against original and patched UAM."""
import argparse
import importlib.util
import json
import os
from pathlib import Path
import shlex
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    parser.add_argument('--ignore-upstream-leaks', action='store_true')
    parser.add_argument('--ignore-upstream-vptr', action='store_true',
                        help='Exclude Mesa exec_list sentinel downcasts from UBSan vptr checks')
    args = parser.parse_args()
    repo = Path(__file__).resolve().parents[2]
    build = args.build.resolve()
    entries = json.loads((build / 'compile_commands.json').read_text())
    main_entry = next(e for e in entries if Path(e['file']).name == 'main.cpp' and Path(e['file']).parent.name == 'source')
    coordinate_entry = next(e for e in entries if Path(e['file']).name == 'st_glsl_to_tgsi.cpp')
    original = (Path(coordinate_entry['directory']) / coordinate_entry['file']).resolve()
    source = (Path(main_entry['directory']) / main_entry['file']).resolve().parent
    spec = importlib.util.spec_from_file_location('prepare', repo / 'tools/prepare-uam-native-coordinates.py')
    prepare = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(prepare)
    try:
        prepare.prepare(original.read_text() + '\n/* changed SDK */')
    except ValueError:
        pass
    else:
        raise AssertionError('Changed SDK source accepted')
    with tempfile.TemporaryDirectory(prefix='uam-native-coordinates-') as directory:
        temp = Path(directory)
        patched = temp / 'st_glsl_to_tgsi.cpp'
        patched.write_text(prepare.prepare(original.read_text()))

        def compile(entry, implementation, name):
            command = shlex.split(entry['command'])
            obj = temp / (name + '.o')
            for flag, value in [('-o', obj), ('-MF', temp / (name + '.d')), ('-MQ', obj)]:
                if flag in command:
                    command[command.index(flag) + 1] = str(value)
            command[-1] = str(implementation)
            command[1:1] = ['-I' + str(source), '-I' + str(original.parent)]
            if args.sanitize:
                command[1:1] = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']
                if args.ignore_upstream_vptr:
                    command.insert(-1, '-fno-sanitize=vptr')
            subprocess.run(command, cwd=entry['directory'], check=True)
            return str(obj)

        fixture = compile(main_entry, repo / 'tests/uam/native_coordinates.cpp', 'fixture')
        replacement = compile(coordinate_entry, patched, 'coordinates')
        commands = subprocess.check_output(['ninja', '-C', str(build), '-t', 'commands', 'uam'], text=True)
        link = shlex.split(commands.splitlines()[-1])

        def replace(command, entry, obj):
            old = (Path(entry['directory']) / entry['output']).resolve()
            positions = [i for i, v in enumerate(command) if (build / v).resolve() == old]
            if len(positions) != 1:
                raise ValueError('Expected exactly one original object')
            command[positions[0]] = obj

        replace(link, main_entry, fixture)
        if args.sanitize:
            link.insert(1, '-fsanitize=address,undefined')
        environment = os.environ.copy()
        if args.sanitize and args.ignore_upstream_vptr:
            print('Explicit UBSan vptr exclusion for Mesa exec_list sentinel downcasts.', flush=True)
        if args.ignore_upstream_leaks:
            environment['ASAN_OPTIONS'] = environment.get('ASAN_OPTIONS', '') + ':detect_leaks=0'
            print('Explicit bounds-only run; upstream leak detection disabled.', flush=True)
        for fixed in [False, True]:
            command = list(link)
            if fixed:
                replace(command, coordinate_entry, replacement)
            executable = temp / ('patched' if fixed else 'original')
            command[command.index('-o') + 1] = str(executable)
            subprocess.run(command, cwd=build, check=True)
            result = subprocess.run([str(executable)], env=environment)
            if result.returncode != (0 if fixed else 1):
                raise AssertionError('Unexpected coordinate fixture result: ' + str(result.returncode))
        print('PASS original reproduces state dependency; patched coordinates require no desktop state; SDK guard rejects changes')


if __name__ == '__main__':
    main()
