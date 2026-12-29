"""Build-only by default. --run needs explicitly staged approved package root."""
import argparse,hashlib,os,subprocess,sys,tempfile
from pathlib import Path
R=Path(__file__).resolve().parents[1];os.chdir(R);sys.path.insert(0,str(R));import build
p=argparse.ArgumentParser();p.add_argument('--run',type=Path);a=p.parse_args()
o=Path('build/slang-adapter-test');o.mkdir(parents=True,exist_ok=True)
objs=['build/native/obj/host/slang_adapter.obj','build/native/obj/host/screen_filter.obj']
subprocess.check_call([sys.executable,'-B','build.py','native',*objs])
cmd='call "%s" >nul 2>nul && cl /nologo /std:c++20 /EHsc /O2 /MT /utf-8 /Iruntime/gpu /Ibuild/native/shaders /Fo%s/test.obj /Fe%s/test.exe tests/slang_adapter_tests.cpp %s /link d3d11.lib dxgi.lib bcrypt.lib' %(build.VARS[0],o.as_posix(),o.as_posix(),' '.join(objs))
subprocess.check_call(cmd,shell=True)
if a.run:
    missing=(o/'absent-preset-package').resolve();assert not missing.exists()
    with tempfile.TemporaryDirectory(prefix='bad-digest-',dir=o) as td:
        bad=Path(td).resolve();assert bad.parent==o.resolve();dest=bad/'shader_runtime'/'librashader.dll';dest.parent.mkdir()
        blob=bytearray((a.run.resolve()/'shader_runtime'/'librashader.dll').read_bytes())
        assert len(blob)==7806464
        assert hashlib.sha256(blob).hexdigest()=='2989939b157683b1e578ead3753bb59ddc11b626a59be1b0176b888effea715d'
        duplicate=bad/'known-duplicate'/'librashader.dll';duplicate.parent.mkdir();duplicate.write_bytes(blob)
        blob[-1]^=1 # same-size tampered file, never execute
        dest.write_bytes(blob)
        for rel in ('shaders/screen/crt-lottes/crt/crt-lottes.slangp','shaders/screen/crt-lottes/crt/shaders/crt-lottes.slang'):
            target=bad/rel;target.parent.mkdir(parents=True,exist_ok=True)
            target.write_bytes((a.run.resolve()/rel).read_bytes())
        subprocess.check_call([str(o/'test.exe'),str(a.run.resolve()),str(missing),str(bad),str(duplicate)])
