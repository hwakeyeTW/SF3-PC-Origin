"""Build/run the source-only synthetic material decoder and scaler assertions on Windows."""
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
import build


def main():
    os.chdir(ROOT)
    out = Path('build/material2d-core-test')
    out.mkdir(parents=True, exist_ok=True)
    os.environ['VSLANG'] = '1033'
    cmd = ('call "%s" >nul 2>nul && cl /nologo /EHsc /std:c++20 /O2 /utf-8 /MT '
           'tests/material2d_core_tests.cpp runtime/gpu/material2d_core.cpp '
           '/Fo:%s\\ /Fe:%s/test.exe') % (build.VARS[0], out.as_posix(), out.as_posix())
    subprocess.check_call(cmd, shell=True)
    subprocess.check_call([str(out / 'test.exe')])
    cmd = ('call "%s" >nul 2>nul && cl /nologo /EHsc /std:c++20 /O2 /utf-8 /MT '
           'tests/material_rcas_modes_tests.cpp runtime/gpu/material2d_core.cpp '
           '/Fo:%s\\ /Fe:%s/rcas-test.exe') % (build.VARS[0], out.as_posix(), out.as_posix())
    subprocess.check_call(cmd, shell=True)
    subprocess.check_call([str(out / 'rcas-test.exe')])


if __name__ == '__main__':
    main()
