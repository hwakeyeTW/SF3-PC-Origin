"""Build and run synthetic native D3D11 material/retained-framebuffer tests.
Requires Windows + installed MSVC Build Tools and a D3D11 FL11 GPU.
No game or media files are consumed. Outputs under build/material2d-renderer-test.
"""
from pathlib import Path
import argparse
import glob
import os
import subprocess
import sys

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--build-only', action='store_true', help='compile harness without opening a GPU device')
args = parser.parse_args()

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / 'build/material2d-renderer-test'
if os.name != 'nt':
    raise SystemExit('Windows D3D11 test')
vs = glob.glob(r'C:\Program Files*\Microsoft Visual Studio\*\*\VC\Auxiliary\Build\vcvars64.bat')
if not vs:
    raise SystemExit('MSVC Build Tools vcvars64.bat not found')
OUT.mkdir(parents=True, exist_ok=True)
# Regenerate exact native shader headers before compiling this standalone harness.
subprocess.run([sys.executable, '-B', 'build.py', 'native',
                'build/native/obj/host/renderer.obj',
                'build/native/obj/host/fsr1_filter.obj'], cwd=ROOT, check=True)
incs = ('runtime/include', 'runtime/gpu', 'build/native/shaders', 'build/gen',
        'third_party/saturn-recomp/runtime/src/machine',
        'third_party/saturn-recomp/runtime/src/video',
        'third_party/saturn-recomp/runtime/src/sound',
        'third_party/saturn-recomp/runtime/src/host')
src = ('tests/material2d_renderer_tests.cpp', 'runtime/gpu/renderer.cpp',
       'runtime/gpu/letters.cpp', 'runtime/gpu/material2d.cpp',
       'runtime/gpu/material2d_core.cpp', 'runtime/gpu/fsr1_filter.cpp',
       'runtime/gpu/bars.cpp', 'runtime/gpu/between.cpp')
exe = OUT / 'material2d_renderer_tests.exe'
cmd = ['cl', '/nologo', '/std:c++20', '/EHsc', '/O2', '/utf-8', '/DNOMINMAX',
       '/D_CRT_SECURE_NO_WARNINGS', '/FIcompat.h', *('/I'+s for s in incs),
       *src, '/Fo:'+str(OUT.relative_to(ROOT))+os.sep, '/Fe:'+str(exe.relative_to(ROOT)),
       '/link', 'd3d11.lib', 'dxgi.lib', 'gdi32.lib', 'user32.lib']
# A local batch file preserves vcvars' environment and cmd quoting on paths
# containing spaces, without changing the caller's shell or installation.
bat = OUT / 'compile.cmd'
bat.write_text('@echo off\ncall "'+vs[0]+'" >nul 2>nul\nif errorlevel 1 exit /b %errorlevel%\n'
               +subprocess.list2cmdline(cmd)+'\nexit /b %errorlevel%\n', encoding='ascii')
subprocess.run(['cmd.exe', '/d', '/c', str(bat.relative_to(ROOT))], cwd=ROOT, check=True)
if not args.build_only:
    subprocess.run([str(exe), str(OUT)], cwd=ROOT, check=True)
