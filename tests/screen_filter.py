"""Build isolated offscreen test using actual product objects. --run requests GPU."""
import argparse
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
import build

def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--run', action='store_true', help='run D3D11 hardware after building')
    ap.add_argument('--warp', action='store_true', help='explicitly opt into software WARP for --run')
    ns = ap.parse_args()
    if ns.warp and not ns.run:
        ap.error('--warp needs --run')
    os.chdir(ROOT)
    out = Path('build/screen-filter-test')
    out.mkdir(parents=True, exist_ok=True)
    objs = ['build/native/obj/host/fsr1_filter.obj', 'build/native/obj/host/screen_filter.obj', 'build/native/obj/host/slang_adapter.obj']
    subprocess.check_call([sys.executable, '-B', 'build.py', 'native', *objs])
    os.environ['VSLANG'] = '1033'
    cmd = ('call "%s" >nul 2>nul && cl /nologo /EHsc /std:c++20 /O2 /MT /Iruntime/gpu '
           '/Ibuild/native/shaders /Fo%s/test.obj /Fe%s/test.exe tests/test_screen_filter.cpp %s /link d3d11.lib dxgi.lib') % (
               build.VARS[0], out.as_posix(), out.as_posix(), ' '.join(objs))
    subprocess.check_call(cmd, shell=True)
    if ns.run:
        subprocess.check_call([str(out / 'test.exe'), *(['--warp'] if ns.warp else [])])

if __name__ == '__main__':
    main()
