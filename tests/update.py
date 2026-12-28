r"""Windows x64 developer prompt, from project root:
mkdir build\update-tests-d
cl /nologo /std:c++20 /DNOMINMAX /DSF3_UPDATE_TEST /EHsc /utf-8 /Iruntime/include /Iruntime/host /Iruntime/native /Fobuild\update-tests-d\ /Febuild\update-tests-d\update_tool.exe tests/update_tool.cpp runtime/native/update.cpp runtime/native/update_source.cpp bcrypt.lib winhttp.lib
python -X utf8 tests/update.py build/update-tests-d/update_tool.exe

Offline adapter: same updater core, fabricated HTTPS response bytes and process-ready callback,
never a real download or simulated EXE launch. After packaging, also validate the actual ZIP
with the installed updater's Python extractor (not a real online upgrade):
python -X utf8 tests/update.py build/update-tests-d/update_tool.exe --package-zip dist/SF3-PC-Origin-hwakeye-mod-v1.0.1.zip --package-dir dist/SF3-PC-Origin --installed-dir OLD/SF3-PC-Origin
OLD must be a clean extraction of the checksum-verified published v1.0.0 ZIP,
not the new package directory or a player's installation. The synthetic core
tests default to a v1.0.1 update_tool.exe; to replay the original v1.0.0
fixture, supply the v1.0.0 tool and --core-version 1.0.0 instead.
"""
import argparse
import hashlib
import io
import json
import re
import stat
import subprocess
import sys
import tempfile
import warnings
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
EXE = 'SF3-PC-Origin.exe'
# Explicit test oracles, never inferred from the tool, header or candidate ZIP.
# Installed core: (previous for recovery, next synthetic release, later release).
CORE_FIXTURES = {'1.0.0': ('0.9.0', '1.0.1', '1.0.2'),
                 '1.0.1': ('1.0.0', '1.0.2', '1.0.3')}
PACKAGE_NAME = 'SF3-PC-Origin-hwakeye-mod-v1.0.1.zip'   # actual release target, not synthetic
PREFIX = 'SF3-PC-Origin/'
# Enumerate the expected release contract independently of extractor implementation.
DOCS = ('使用說明.txt', '安裝說明.txt', '使い方.txt', 'インストールガイド.txt', '授權.txt', 'ライセンス.txt')
titles = ('sc1jp', 'sc2jp', 'sc3jp', 'scpjp')
REQUIRED = {EXE,*DOCS,'lang/font12-OFL.txt','lang/font12.bin','games/portraits.json',
            *(f'games/{title}.json' for title in titles),
            *(f'lang/{title}.zh-TW.txt' for title in titles),
            *(f'converter/{name}.py' for name in ('convert','analyze','emit','native','isa','image','media','faces','blood','portraits','update','say')),
            *(f'licenses/{name}.txt' for name in ('SF3-PC-Origin','saturn-recomp','saturn-recomp-third-party','musashi','softfloat',
                                                   'font-ark-pixel-OFL','font-cubic-11-OFL','font-galmuri','sfiii-native')),
            'converter/python/python.exe','converter/python/python3.dll','converter/python/LICENSE.txt'}
TRIPLE = {f'converter/python/python312.{suffix}' for suffix in ('dll','zip','_pth')}
OPTIONAL = {f'converter/python/{name}' for name in ('vcruntime140.dll','vcruntime140_1.dll','_socket.pyd',
            'select.pyd','_multiprocessing.pyd','_queue.pyd','_overlapped.pyd','_asyncio.pyd','_ctypes.pyd','unicodedata.pyd')}
PYTHON = re.compile(r'converter/python/(python3[0-9]{1,2})\.(dll|zip|_pth)')
FALLBACK_RUNTIME = re.compile(r'converter/python/libffi[-0-9]*\.dll')
player = ['saves/SF3.bup', 'saves/quick/scpjp.state', 'settings.ini', 'games/sc2jp.blood', 'games/sc3jp.faces',
          'games/imported/a', 'games/sc3jp.stage-X/a', 'games/sc1jp.rollback/a', 'games/scpjp/Media.txt',
          'games/sc1jp/Data/a', 'games/sc1jp/Meta.dat', 'games/sc2jp/Raw.dat', 'games/sc2jp/Track2.wav',
          'games/sc1jp/sc1jp.sf3', 'lang/my-notes.txt', 'converter/player.py', 'other.txt']
replaced = (EXE, 'games/sc1jp.json', '使用說明.txt')
CASES = 0


def inventory(names):
    names = set(names)
    triples = {}
    for n in names:
        if p := PYTHON.fullmatch(n):
            triples.setdefault(p.group(1),set()).add(p.group(2))
        else:
            assert n in REQUIRED or n in OPTIONAL or FALLBACK_RUNTIME.fullmatch(n), n
    assert REQUIRED <= names, sorted(REQUIRED - names)
    assert len(triples)==1 and next(iter(triples.values()))=={'dll','zip','_pth'}, triples


def zip_fixture(extra=(), omit=(), symlink=False):
    data = io.BytesIO()
    names = (REQUIRED | TRIPLE) - set(omit)
    with warnings.catch_warnings(), zipfile.ZipFile(data, 'w') as z:
        warnings.simplefilter('ignore', UserWarning)  # deliberate duplicate entry negative
        for n in sorted(names):
            z.writestr(PREFIX+n, b'new')
        for n in extra:
            z.writestr(PREFIX+n, b'new')
        if symlink:
            link = zipfile.ZipInfo(PREFIX+'converter/python/libffi-8.dll')
            link.create_system = 3
            link.external_attr = (stat.S_IFLNK | 0o777) << 16
            z.writestr(link,b'../../saves/SF3.bup')
    return data.getvalue(), names


def case(tool, mode='success', expect=2, extra=(), omit=(), *, tag, fields=None,
         mutate_asset=None, raw=None, symlink=False, retry=False, flags=None, asset_name=None, download_tag=None):
    global CASES
    data, names = zip_fixture(extra, omit, symlink)
    with tempfile.TemporaryDirectory(prefix='update 測試 ') as temp:
        root = Path(temp)
        def run(action):
            p = subprocess.run([str(tool),sys.executable,str(ROOT/'converter/update.py'),action],
                               cwd=root,capture_output=True,timeout=100,creationflags=subprocess.CREATE_NO_WINDOW)
            return p

        for n in [*player, '.update-fixture', *replaced]:
            (root/n).parent.mkdir(parents=True,exist_ok=True)
            (root/n).write_bytes(b'old')
        name = asset_name if asset_name is not None else 'SF3-PC-Origin-' + tag + '.zip'
        url_tag = download_tag if download_tag is not None else tag
        url = 'https://github.com/hwakeyeTW/SF3-PC-Origin/releases/download/' + url_tag + '/' + name
        asset = dict(name=name,digest='sha256:'+hashlib.sha256(data).hexdigest(),browser_download_url=url,size=len(data))
        if mutate_asset: mutate_asset(asset)
        meta = dict(tag_name=tag,draft=False,prerelease=False,assets=[asset],body=None)
        if fields:
            fields(meta)
        metadata = raw(meta) if raw else json.dumps(meta).encode()
        (root/'release.json').write_bytes(metadata)
        (root/'payload.zip').write_bytes(data[:30] if mode=='half' else data)
        if mode=='busy':
            (root/'update').mkdir()
            (root/'update/foreign.txt').write_bytes(b'mine')
        p = run(mode)
        assert p.returncode==expect,(mode,tag,extra,omit,metadata[:200],p.returncode,p.stderr[-500:])
        if flags is not None:
            assert p.stdout.strip().splitlines()[-1] == flags.encode(),p.stdout
        if mode=='interrupt':
            p=run('recover')
            assert p.returncode==0,p.stderr
        if mode in ('look','look-ja') or expect in (3,4,5,6,7):
            assert not (root/'download-called').exists(),mode
        if mode=='busy':
            assert (root/'update/foreign.txt').read_bytes()==b'mine'
        else:
            assert not (root/'update').exists(),(mode,expect)
        applied = expect==0 and mode not in ('look','look-ja','policy')
        for n in player:
            assert (root/n).read_bytes()==b'old',n
        for n in replaced:
            assert (root/n).read_bytes()==(b'new' if applied else b'old'),(mode,n)
        for n in names-set(replaced):
            assert (root/n).is_file()==applied,(mode,n)
            if applied: assert (root/n).read_bytes()==b'new',n
        if retry:
            assert expect==2 and mode not in ('busy','interrupt') and not extra and not omit
            # The same fixture is now intact; retry immediately, with no deletion by the test.
            (root/'payload.zip').write_bytes(data)
            p=run('success')
            assert p.returncode==0,(mode,p.stderr[-500:])
            assert not (root/'update').exists(),mode
            for n in REQUIRED|TRIPLE: assert (root/n).read_bytes()==b'new',n
            for n in player: assert (root/n).read_bytes()==b'old',n
        CASES += 1


def raw_json(meta, change):
    return change(json.dumps(meta)).encode()


def journal_cases(tool, previous, installed, target):
    cases = 0
    for mode in ('owned-stale','foreign','owned-unknown','new-version-pending','new-version-committed',
                 'bad-live','duplicate','bad-hash','bad-path','bad-version','exe-order','old-version-partial','old-version-committed'):
        with tempfile.TemporaryDirectory(prefix='update recovery ') as temp:
            root = Path(temp)
            def put(n,data):
                p=root/n; p.parent.mkdir(parents=True,exist_ok=True); p.write_bytes(data)
            def snap():
                return {p.relative_to(root).as_posix():p.read_bytes() for p in root.rglob('*') if p.is_file()}
            def sh(data):return hashlib.sha256(data).hexdigest()
            put('.update-fixture',b'old')
            for n in player:put(n,b'old')
            if mode=='foreign':
                put('update/release.zip',b'foreign')
            else:
                put('update/owned',b'SF3-PC-Origin update transaction 1\n')
            if mode in ('owned-stale','owned-unknown'):
                put('update/release.zip',b'incomplete')
                put('update/new/games/sc1jp.json',b'partial')
                if mode=='owned-unknown':put('update/other.txt',b'foreign')
            if mode not in ('owned-stale','foreign','owned-unknown'):
                current_before=mode.startswith('old-version')
                start,end=(installed,target) if current_before else (previous,installed)
                if mode=='bad-version':start=end
                names=sorted((REQUIRED|TRIPLE)-{EXE})+[EXE]
                if mode=='exe-order':names=[EXE]+names[:-1]
                rows=['SF3_UPDATE_TXN_1',start,end]
                for n in names:
                    if n==EXE:
                        put(n,b'new');put('update/old/'+n,b'old')
                        rows.append(f'R\t{n}\t{sh(b"old")}\t{sh(b"new")}')
                    elif n=='インストールガイド.txt':
                        put(n,b'new');rows.append(f'N\t{n}\t-\t{sh(b"new")}')
                    else:
                        put(n,b'old');rows.append(f'S\t{n}\t{sh(b"old")}\t{sh(b"old")}')
                if mode=='bad-live':put('games/sc1jp.json',b'foreign bytes')
                if mode=='duplicate':rows.insert(-1,rows[-2])
                if mode=='bad-hash':rows[-2]=rows[-2][:-1]+'z'
                if mode=='bad-path':rows[-2]=f'N\tgames/sc1jp/Data/foreign\t-\t{sh(b"new")}'
                put('update/swapping',('\n'.join(rows)+'\n').encode())
                if mode in ('new-version-committed','old-version-committed'):
                    put('update/committed',b'SF3_UPDATE_COMMITTED_1\n')
            before=snap()
            p=subprocess.run([str(tool),sys.executable,str(ROOT/'converter/update.py'),'recover'],cwd=root,
                             capture_output=True,timeout=100,creationflags=subprocess.CREATE_NO_WINDOW)
            ok=mode in ('owned-stale','new-version-pending','new-version-committed','old-version-partial')
            assert p.returncode==(0 if ok else 2),(mode,p.returncode,p.stderr[-500:])
            if ok:
                assert not (root/'update').exists(),mode
                if mode=='old-version-partial':
                    assert (root/EXE).read_bytes()==b'old'
                    assert not (root/'インストールガイド.txt').exists()
                elif mode.startswith('new-version'):
                    assert (root/EXE).read_bytes()==b'new'
                    assert (root/'インストールガイド.txt').read_bytes()==b'new'
                for n in player:assert (root/n).read_bytes()==b'old'
            else:
                assert before==snap(),mode  # refused state remains byte-for-byte intact
            cases+=1
    print('PASS:',cases,'stale, equal/new-version cleanup, partial rollback and corrupt journal cases')


def check_package(package_zip, package_dir, installed_dir):
    # Compare the complete, clean generated package and zipped files (not a game installation).
    assert package_zip.name == PACKAGE_NAME, 'unexpected release asset name'
    assert not installed_dir.samefile(package_dir), 'use the old installed extractor, not the candidate copy'
    with zipfile.ZipFile(package_zip) as z:
        files = [i for i in z.infolist() if not i.is_dir()]
        assert all(i.filename.startswith(PREFIX) for i in files)
        names = [i.filename[len(PREFIX):] for i in files]
        assert len(names)==len(set(n.casefold() for n in names)), "duplicate package member"
        inventory(names)
        actual = {n:hashlib.sha256(z.read(PREFIX+n)).digest() for n in names}
        for n in DOCS:
            assert actual[n]==hashlib.sha256((ROOT/'docs/player'/n).read_bytes()).digest(),n
    source = {p.relative_to(package_dir).as_posix():hashlib.sha256(p.read_bytes()).digest()
              for p in package_dir.rglob('*') if p.is_file()}
    assert source==actual, 'ZIP differs from prepared player package'
    with tempfile.TemporaryDirectory(prefix='update package ') as temp:
        to = Path(temp)/'new'
        # Exercise actual shipped Python and old-then-current installed extractor. No EXE launch.
        interpreter = installed_dir/'converter/python/python.exe'
        parser = installed_dir/'converter/update.py'
        p = subprocess.run([str(interpreter),'-B',str(parser),str(package_zip),str(to)],cwd=temp,
                           capture_output=True,timeout=100,creationflags=subprocess.CREATE_NO_WINDOW)
        assert p.returncode==0,(p.returncode,p.stdout[-1000:],p.stderr[-1000:])
        extracted = {p.relative_to(to).as_posix():hashlib.sha256(p.read_bytes()).digest()
                     for p in to.rglob('*') if p.is_file()}
        assert actual==extracted,'installed extractor differs from complete package'
    print('PASS: actual full ZIP, exact installed extractor, all',
          len(actual),'files byte-identical; no EXE launch or live update')


def main():
    global CASES
    if not __debug__: sys.exit('assertions required')
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('tool',type=Path)
    ap.add_argument('--core-version', choices=CORE_FIXTURES, default='1.0.1',
                    help='installed version compiled into the synthetic Windows test tool')
    ap.add_argument('--package-zip',type=Path)
    ap.add_argument('--package-dir',type=Path)
    ap.add_argument('--installed-dir',type=Path)
    args=ap.parse_args()
    tool=args.tool.resolve(strict=True)
    package=[args.package_zip,args.package_dir,args.installed_dir]
    if any(package) and not all(package): ap.error('all three package paths are required')
    installed = args.core_version
    previous,target,later = CORE_FIXTURES[installed]
    target_tag = 'hwakeye-mod-v' + target
    def c(*a, **kw):
        kw.setdefault('tag',target_tag)
        case(tool,*a,**kw)
    c('policy',0)             # only pure URL rules
    c(expect=0)
    c('look',0,flags=f'{target} 0 0')
    for tag in ('v1.12.0','hwakeye-mod-v1.0.1-alpha','hwakeye-mod-v01.0.1','hwakeye-mod-v1.0','hwakeye-mod-v1.0.1 ',
                'hwakeye-mod-v4294967296.0.0','hwakeye-mod-v1.-1.1','hwakeye-mod-v1.0.1.0'):
        c(expect=4,tag=tag)
    c(expect=3,tag='hwakeye-mod-v'+installed)
    c(expect=7,tag='hwakeye-mod-v0.99.9')
    c('look',0,tag='hwakeye-mod-v1.1.0',flags='1.1.0 0 0')
    # Release qualification and the persistent journal use the same INT_MAX
    # component limit. Exercise both a complete transaction and crash recovery.
    c(expect=0,tag='hwakeye-mod-v2147483647.0.0')
    c('interrupt',9,tag='hwakeye-mod-v2147483647.2147483647.2147483647')
    for component in ('2147483648','4294967295'):
        for tag in (f'hwakeye-mod-v{component}.0.0',f'hwakeye-mod-v1.{component}.0',f'hwakeye-mod-v1.0.{component}'):
            c(expect=4,tag=tag)  # no download, no staging, no player changes
    # Match the release tag, filename, and URL as a single identity. The old
    # unpublished channel must never be eligible, even for a newer number.
    old_tag = 'fork-v'+target
    old_name = 'SF3-PC-Origin_'+old_tag+'.zip'
    new_name = 'SF3-PC-Origin-'+target_tag+'.zip'
    c(expect=4,tag=old_tag,asset_name=old_name)
    c(expect=4,tag=old_tag,asset_name=new_name)
    c(expect=4,asset_name=old_name)
    c(expect=4,asset_name='SF3-PC-Origin_'+target_tag+'.zip')
    c(expect=4,asset_name=f'SF3-PC-Origin-hwakeye-mod-v{later}.zip')
    c(expect=4,asset_name=new_name,download_tag=old_tag)
    c(expect=4,asset_name=new_name,download_tag='hwakeye-mod-v'+later)
    c('no-release',5); c('no-release-with-body',4)
    c('check-cancel',6); c('check-fail',4)
    for fields in (lambda m:m.update(prerelease=True),lambda m:m.update(draft=True),
                   lambda m:m.update(draft='false'),lambda m:m.update(prerelease=0),
                   lambda m:m.pop('draft'),lambda m:m.pop('tag_name'),
                   lambda m:m.update(tag_name=1),lambda m:m.update(assets={}),
                   lambda m:m.update(assets=[]),lambda m:m.update(assets=[None]),
                   lambda m:m['assets'].append(dict(m['assets'][0])),
                   lambda m:m.update(body=['text']),lambda m:m.update(body={'text':1})):
        c(expect=4,fields=fields)
    for raw in (
        lambda m:raw_json(m,lambda s:'['+s+']'),
        lambda m:raw_json(m,lambda s:s[:-1]+', "tag_name":'+json.dumps(target_tag)+'}'),
        lambda m:raw_json(m,lambda s:s[:-1]+', "tag_nam\\u0065":'+json.dumps(target_tag)+'}'),
        lambda m:raw_json(m,lambda s:s.replace('"size":','"size":1, "size":',1)),
        lambda m:raw_json(m,lambda s:s.replace('"body": null','"body": "\\ud800"')),
        lambda m:raw_json(m,lambda s:s+' garbage'),
        lambda m:json.dumps(m).encode()+b'\xff',
        lambda m:b'x'*(4*1024*1024+1)):
        c(expect=4,raw=raw)
    for mutate in (
        lambda a:a.update(name=f'SF3-PC-Origin_v{target}.zip'),
        lambda a:a.update(browser_download_url=a['browser_download_url'].replace('hwakeyeTW','Chienlin1014')),
        lambda a:a.update(browser_download_url=a['browser_download_url']+'?other'),
        lambda a:a.update(browser_download_url=a['browser_download_url'].replace('https://','http://')),
        lambda a:a.update(digest='sha256:'+'z'*64),
        lambda a:a.update(digest='sha256:'+'1'*63),
        lambda a:a.pop('digest'),
        lambda a:a.update(digest=None),
        lambda a:a.update(size=str(a['size'])),
        lambda a:a.update(size=0),
        lambda a:a.update(size=-1),
        lambda a:a.update(size=1.5),
        lambda a:a.update(size=200*1024*1024+1),
        lambda a:a.update(size=True)):
        c(expect=4,mutate_asset=mutate)
    c('look',0,fields=lambda m:m.update(body=f'## 更新內容\n- 測試 🚀\n<!-- sf3:reconvert {target} -->\n<!-- sf3:quicksaves {later} -->'),
      flags=f'{target} 1 0')
    c('look-ja',0,fields=lambda m:m.update(body=f'## 更新内容\n- テスト\n<!-- sf3:quicksaves {target} -->'),
      flags=f'{target} 0 1')
    c(mutate_asset=lambda a:a.update(digest='sha256:'+'1'*64))
    for mode in ('cancel','cancel-unpacked','cancel-boundary','broken','half','swap-locked'):
        c(mode,retry=True)
    c('cancel-commit',0)
    c('busy')
    c('interrupt',9)
    for name in [*player,'../other.txt','games/SC1JP.JSON','games/sc1jp.json.',
                 'lang/sc1jp.pic','games\\sc1jp.json','converter/python/python313.dll',
                 'インストールガイド.txt']:
        c(extra=(name,))
    for n in ('インストールガイド.txt','converter/python/python312._pth','converter/say.py',
              'licenses/font-galmuri.txt','lang/sc2jp.zh-TW.txt',EXE):
        c(omit=(n,))
    c(symlink=True)
    print('PASS:',CASES,'isolated synthetic source, version, metadata, full inventory, digest, transfer, cancellation, retry, recovery and protected-path cases')
    journal_cases(tool,previous,installed,target)
    if all(package): check_package(*(p.resolve(strict=True) for p in package))


if __name__=='__main__': main()
