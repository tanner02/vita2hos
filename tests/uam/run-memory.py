"""Test the production bounded writer against an existing real UAM host build."""
import argparse
import importlib.util
import json
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build',type=Path,required=True)
    parser.add_argument('--sanitize',action='store_true')
    parser.add_argument('--reference-only',action='store_true',help='Run only the original file writer, for upstream baseline checks')
    parser.add_argument('--ignore-upstream-leaks',action='store_true',help='Explicitly disable leak detection; address/undefined checks remain enabled')
    parser.add_argument('--input',type=Path,action='append',default=[])
    parser.add_argument('--optimizer-source',type=Path,help='Compile and link this optimizer implementation in place of the host build object')
    args=parser.parse_args();build=args.build.resolve();repo=Path(__file__).resolve().parents[2]
    if args.ignore_upstream_leaks and not args.sanitize:parser.error('--ignore-upstream-leaks requires --sanitize')
    entries=json.loads((build/'compile_commands.json').read_text())
    main_entry=next(e for e in entries if Path(e['file']).name=='main.cpp' and Path(e['file']).parent.name=='source')
    source=(Path(main_entry['directory'])/main_entry['file']).resolve().parent
    spec=importlib.util.spec_from_file_location('prepare',repo/'tools/prepare-uam-memory-header.py')
    prepare=importlib.util.module_from_spec(spec);spec.loader.exec_module(prepare)
    with tempfile.TemporaryDirectory(prefix='uam-memory-') as directory:
        temporary=Path(directory);header=temporary/'uam/compiler_iface.h';header.parent.mkdir()
        original=(source/'compiler_iface.h').read_text();header.write_text(prepare.prepare(original))
        interface_entry=next(e for e in entries if Path(e['file']).name=='compiler_iface.cpp')
        interface_copy=header.with_suffix('.cpp');interface_copy.write_text((source/'compiler_iface.cpp').read_text())
        # The original class fields and methods are unchanged; only a friend declaration is added.
        assert header.read_text().replace('\tfriend bool v2h_uam_output(const DekoCompiler &, void *, uint32_t, uint32_t *);\n','')==original.replace('\r\n','\n')
        objects=[]
        for index,implementation in enumerate([repo/'tests/uam/memory_writer.cpp',repo/'source/uam_memory_writer.cpp',interface_copy]):
            entry=interface_entry if index==2 else main_entry
            command=shlex.split(entry['command']);obj=temporary/f'part-{index}.o';objects.append(str(obj))
            for flag,value in [('-o',obj),('-MF',temporary/f'part-{index}.d'),('-MQ',obj)]:
                if flag in command:command[command.index(flag)+1]=str(value)
            command[-1]=str(implementation)
            command[1:1]=['-I'+str(temporary),'-I'+str(repo/'include'),'-I'+str(source)]
            if args.sanitize:command[1:1]=['-fsanitize=address,undefined','-fno-sanitize-recover=all']
            subprocess.run(command,cwd=entry['directory'],check=True)
        commands=subprocess.check_output(['ninja','-C',str(build),'-t','commands','uam'],text=True)
        link=shlex.split(commands.splitlines()[-1]);main_object=(Path(main_entry['directory'])/main_entry['output']).resolve()
        positions=[i for i,v in enumerate(link) if (build/v).resolve()==main_object]
        if len(positions)!=1:raise ValueError('Expected exactly one CLI main object')
        link[positions[0]:positions[0]+1]=objects
        original_interface=(Path(interface_entry['directory'])/interface_entry['output']).resolve()
        positions=[i for i,v in enumerate(link) if (build/v).resolve()==original_interface]
        if len(positions)!=1:raise ValueError('Expected exactly one compiler interface object')
        del link[positions[0]]
        if args.optimizer_source:
            optimizer_entry=next(e for e in entries if Path(e['file']).name=='nv50_ir_peephole.cpp')
            command=shlex.split(optimizer_entry['command']);obj=temporary/'optimizer.o'
            for flag,value in [('-o',obj),('-MF',temporary/'optimizer.d'),('-MQ',obj)]:
                if flag in command:command[command.index(flag)+1]=str(value)
            command[-1]=str(args.optimizer_source.resolve())
            if args.sanitize:command[1:1]=['-fsanitize=address,undefined','-fno-sanitize-recover=all']
            subprocess.run(command,cwd=optimizer_entry['directory'],check=True)
            original_optimizer=(Path(optimizer_entry['directory'])/optimizer_entry['output']).resolve()
            positions=[i for i,v in enumerate(link) if (build/v).resolve()==original_optimizer]
            if len(positions)!=1:raise ValueError('Expected exactly one optimizer object')
            link[positions[0]]=str(obj)
        if args.sanitize:link.insert(1,'-fsanitize=address,undefined')
        executable=temporary/'memory-check';link[link.index('-o')+1]=str(executable)
        subprocess.run(link,cwd=build,check=True)
        environment=os.environ.copy();environment.pop('V2H_UAM_FILE_ONLY',None)
        if args.reference_only:environment['V2H_UAM_FILE_ONLY']='1'
        if args.ignore_upstream_leaks:
            environment['ASAN_OPTIONS']=environment.get('ASAN_OPTIONS','')+':detect_leaks=0'
            print('Explicit bounds-only run: upstream leak detection disabled; ASan/UBSan remain active.',flush=True)
        subprocess.run([str(executable),str(temporary),*[str(p.resolve()) for p in args.input]],check=True,env=environment)
    return 0

if __name__=='__main__':raise SystemExit(main())
