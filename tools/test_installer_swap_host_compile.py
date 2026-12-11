#!/usr/bin/env python3
"""Compile changed installer C and GUI translation units as host objects."""
import argparse
from pathlib import Path
import shlex
import shutil
import subprocess
from runtime_test_dependencies import INSTALLER_HOST_INCLUDES
ROOT=Path(__file__).resolve().parents[1]
def run(argv):
    print('+ '+shlex.join(argv),flush=True)
    rc=subprocess.run(argv,cwd=ROOT,check=False).returncode
    print('exit='+str(rc),flush=True);return rc
def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--output',type=Path,required=True)
    p.add_argument('--fltk-include',type=Path,required=True);a=p.parse_args();a.output.mkdir(parents=True,exist_ok=False)
    cc=shutil.which('clang');cxx=shutil.which('clang++');assert cc and cxx
    base_headers=['-idirafter','userland/runtime/include','-idirafter','include']
    headers=INSTALLER_HOST_INCLUDES
    compat=(a.output/'host-mount-compat.h').resolve()
    compat.write_text('#include <sys/mount.h>\n')
    sources=['install_ops.c','installer_capacity.c','installer_swap.c','installer_swap_bundle.c',
             'installer_swap_config.c','installer_swap_prepare.c','installer_swap_storage.c','installer_tty.c',
             'installer_timezone.c','installer_tui.c','installer_tui_job.c','installer_job.c','installer_log.c','installer_package_progress.c']
    for name in sources:
        selected_headers=base_headers if name=='installer_swap_storage.c' else headers
        # glibc must see the XSI feature level before the forced include.
        feature_flags=['-D_XOPEN_SOURCE=700'] if name=='installer_tui.c' else []
        cmd=[cc,'-std=gnu11','-D_GNU_SOURCE','-O1','-Wall','-Wextra',*feature_flags,*selected_headers,'-include',str(compat),'-c',
             'userland/apps/installer/'+name,'-o',str((a.output/name.replace('.c','.o')).resolve())]
        if run(cmd):return 1
    # Keep the host libc's linux/limits.h ahead of ReliefNT's UAPI headers.
    cxx_headers=['-Iinclude','-idirafter','userland/runtime/include','-Ikernel/reliefnt/include','-idirafter','kernel/reliefnt/include/uapi']
    cmd=[cxx,'-std=gnu++17','-O1','-Wall','-Wextra','-isystem',str(a.fltk_include.resolve()),*cxx_headers,
         '-c','userland/apps/installer/main.cpp','-o',str((a.output/'main.o').resolve())]
    if run(cmd):return 1
    print('PASS changed console/backend and FLTK source units compiled as host objects')
    return 0
if __name__=='__main__':raise SystemExit(main())
