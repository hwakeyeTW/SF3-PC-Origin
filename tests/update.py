"""Windows x64 developer prompt, from project root:
cl /nologo /std:c++20 /DNOMINMAX /EHsc /utf-8 /Iruntime/include /Iruntime/host /Fobuild/update_tool.obj /Febuild/update_tool.exe tests/update_tool.cpp bcrypt.lib
python -X utf8 tests/update.py build/update_tool.exe

The native updater exists only in this offline harness. No server or release is contacted.
"""
import hashlib, io, json, subprocess, sys, tempfile, zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOL = Path(sys.argv[1]).resolve()
EXE = 'SF3-PC-Origin.exe'
TAG = 'fork-v0.2.0'
NAME = 'SF3-PC-Origin_' + TAG + '.zip'
URL = 'https://github.com/hwakeyeTW/SF3-PC-Origin/releases/download/' + TAG + '/' + NAME
player = ['saves/SF3.bup', 'saves/quick/scpjp.state', 'settings.ini', 'games/sc2jp.blood', 'games/sc3jp.faces',
          'games/imported/a', 'games/sc3jp.stage-X/a', 'games/sc1jp.rollback/a', 'games/scpjp/Media.txt',
          'games/sc1jp/Data/a', 'games/sc1jp/Meta.dat', 'games/sc2jp/Raw.dat', 'games/sc2jp/Track2.wav',
          'games/sc1jp/sc1jp.sf3', 'lang/my-notes.txt', 'converter/player.py', 'other.txt']


def case(mode='success', expect=2, extra='', tag=TAG, prerelease=False, **changes):
    with tempfile.TemporaryDirectory(prefix='update 測試 ') as temp:
        root = Path(temp)
        def run(action):
            p = subprocess.run([TOOL, sys.executable, ROOT/'converter/update.py', action], cwd=root, capture_output=True)
            return p.returncode

        for n in [*player, '.update-fixture', EXE, 'games/sc1jp.json']:
            (root/n).parent.mkdir(parents=True, exist_ok=True)
            (root/n).write_bytes(b'old')
        buffer = io.BytesIO()
        with zipfile.ZipFile(buffer, 'w') as z:
            for n in [EXE, 'games/sc1jp.json', 'converter/convert.py', 'converter/update.py', 'converter/python/python.exe', extra]:
                if n: z.writestr('SF3-PC-Origin/' + n, b'new')
        data = buffer.getvalue()
        asset = dict(name=NAME, digest='sha256:' + hashlib.sha256(data).hexdigest(), browser_download_url=URL, size=len(data))
        asset.update(changes)
        (root/'release.json').write_text(json.dumps(dict(tag_name=tag, draft=False, prerelease=prerelease, assets=[asset])))
        (root/'payload.zip').write_bytes(data[:30] if mode == 'half' else data)
        if mode == 'busy':
            (root/'update').mkdir()
            (root/'update/new').write_bytes(b'mine')
        result = run(mode)
        assert result == expect, (mode, tag, extra, changes, result)
        if mode == 'interrupt':
            assert run('recover') == 0
        if mode == 'busy':
            assert (root/'update/new').read_bytes() == b'mine'
        assert not (root/'update/swapping').exists()
        for n in player:
            assert (root/n).read_bytes() == b'old', n
        for n in (EXE, 'games/sc1jp.json'):
            assert (root/n).read_bytes() == (b'new' if not expect else b'old')
        assert (root/'converter/convert.py').exists() == (not expect)
        if mode == 'cancel':
            assert not (root/'update/new').exists()


if not __debug__: sys.exit('assertions required')
case(expect=0)
for tag in ('v1.12.0', 'fork-v0.2.0-alpha', 'fork-v00.2.0', 'fork-v1.0', 'fork-v0.2.0 '):
    case(expect=4, tag=tag)
case(expect=3, tag='fork-v0.1.0')
case(expect=4, prerelease=True)
case(expect=4, name='SF3-PC-Origin_v0.2.0.zip')
case(expect=4, browser_download_url=URL.replace('hwakeyeTW', 'Chienlin1014'))
case(expect=4, browser_download_url=URL+'?other')
case(digest='sha256:'+'1'*64)
case(expect=4, digest='sha256:'+'z'*64)
for mode in ('cancel', 'broken', 'rollback', 'half', 'busy'): case(mode)
case('interrupt', 9)
for name in [*player, '../other.txt', 'games/SC1JP.JSON', 'games/sc1jp.json.', 'lang/sc1jp.pic']: case(extra=name)
print('PASS: isolated release, source, version, digest, transfer, cancellation, rollback, recovery and protected paths')
