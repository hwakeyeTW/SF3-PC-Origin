r"""Windows x64 developer prompt, from project root:
mkdir build\update-tests-d
cl /nologo /std:c++20 /DNOMINMAX /DSF3_UPDATE_TEST /EHsc /utf-8 /Iruntime/include /Iruntime/host /Iruntime/native /Fobuild\update-tests-d\ /Febuild\update-tests-d\update_tool.exe tests/update_tool.cpp runtime/native/update.cpp runtime/native/update_source.cpp bcrypt.lib winhttp.lib
python -X utf8 tests/update.py build/update-tests-d/update_tool.exe

Offline adapter: same updater core, fabricated HTTPS response and process-ready callback.
No actual product EXE launch, online request, player data or power-loss proof.
Use tests/package_manifest_python.py with tests/update_manifest.cpp for parser/ZIP parity.
"""
import argparse
import hashlib
import io
import json
import os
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
REQUIRED.add('converter/package_manifest.py')
TRIPLE = {f'converter/python/python312.{suffix}' for suffix in ('dll','zip','_pth')}
OPTIONAL = {f'converter/python/{name}' for name in ('vcruntime140.dll','vcruntime140_1.dll','_socket.pyd',
            'select.pyd','_multiprocessing.pyd','_queue.pyd','_overlapped.pyd','_asyncio.pyd','_ctypes.pyd','unicodedata.pyd')}
PYTHON = re.compile(r'converter/python/(python3[0-9]{1,2})\.(dll|zip|_pth)')
FALLBACK_RUNTIME = re.compile(r'converter/python/libffi[-0-9]*\.dll')
player = ['saves/SF3.bup', 'saves/quick/scpjp.state', 'settings.ini', 'games/sc2jp.blood', 'games/sc3jp.faces',
          'games/imported/a', 'games/sc3jp.stage-X/a', 'games/sc1jp.rollback/a', 'games/scpjp/Media.txt',
          'games/sc1jp/Data/a', 'games/sc1jp/Meta.dat', 'games/sc2jp/Raw.dat', 'games/sc2jp/Track2.wav',
          'games/sc1jp/sc1jp.sf3', 'lang/my-notes.txt', 'converter/player.py', 'other.txt','shader-settings.ini','shader-settings.ini.tmp.1.2','settings.ini.new','custom/mine.txt']
CASES = 0


INSTALLED='1.0.1'
MANIFEST='package.manifest'
def sha(b): return hashlib.sha256(b).hexdigest()
def manifest(version,payload):
    rows=['SF3_MANAGED_MANIFEST_1','product=SF3-PC-Origin','channel=hwakeye-mod-v',
          'version='+version,'files='+str(len(payload))]
    rows += [f'{sha(payload[n])}\t{len(payload[n])}\t{n}' for n in sorted(payload,key=lambda n:n.encode('utf8'))]
    return ('\n'.join(rows)+'\n').encode('utf8')
def payloads(target='1.0.2'):
    old={n:('old:'+n).encode() for n in REQUIRED|TRIPLE|{'licenses/retired.txt'}}
    newnames=(REQUIRED|{f'converter/python/python313.{s}' for s in ('dll','zip','_pth')}|
              {'shader_runtime/next.dll','shaders/new/preset.slangp','licenses/additional.txt'})
    new={n:('new:'+n).encode() for n in newnames}
    new['lang/sc1jp.zh-TW.txt']=old['lang/sc1jp.zh-TW.txt'] # S
    old[MANIFEST]=manifest(INSTALLED,old);new[MANIFEST]=manifest(target,new)
    return old,new
def zip_fixture(new,extra=(),omit=(),symlink=False):
    data=io.BytesIO()
    with warnings.catch_warnings(),zipfile.ZipFile(data,'w') as z:
        warnings.simplefilter('ignore',UserWarning)
        for n in sorted(new):
            if n not in omit:z.writestr(PREFIX+n,new[n])
        for n in extra:z.writestr(PREFIX+n,b'new')
        if symlink:
            link=zipfile.ZipInfo(PREFIX+'converter/python/libffi-8.dll')
            link.create_system=3;link.external_attr=(stat.S_IFLNK|0o777)<<16
            z.writestr(link,b'../../saves/SF3.bup')
    return data.getvalue()
def put(root,n,data):
    p=root/n;p.parent.mkdir(parents=True,exist_ok=True);p.write_bytes(data)
def prepare(root,target,extra=(),omit=(),symlink=False,tag=None,fields=None,mutate_asset=None,raw=None,asset_name=None,download_tag=None,half=False):
    old,new=payloads(target)
    for n in player:put(root,n,b'player')
    for n,b in old.items():put(root,n,b)
    put(root,'.update-fixture',b'yes')
    data=zip_fixture(new,extra,omit,symlink)
    tag=tag or 'hwakeye-mod-v'+target
    name=asset_name or 'SF3-PC-Origin-'+tag+'.zip'
    url='https://github.com/hwakeyeTW/SF3-PC-Origin/releases/download/'+(download_tag or tag)+'/'+name
    asset=dict(name=name,digest='sha256:'+sha(data),browser_download_url=url,size=len(data))
    if mutate_asset:mutate_asset(asset)
    meta=dict(tag_name=tag,draft=False,prerelease=False,assets=[asset],body=None)
    if fields: fields(meta)
    put(root,'release.json',raw(meta) if raw else json.dumps(meta).encode())
    put(root,'payload.zip',data[:30] if half else data)
    return old,new,data
def run(tool,root,mode):
    return subprocess.run([str(tool),sys.executable,str(ROOT/'converter/update.py'),mode],cwd=root,
                          capture_output=True,timeout=100,creationflags=subprocess.CREATE_NO_WINDOW)
def check_live(root,old,new,applied):
    want,other=(new,old) if applied else (old,new)
    for n,b in want.items():assert (root/n).read_bytes()==b,('want',n)
    for n in other.keys()-want.keys():assert not (root/n).exists(),('unexpected',n)
    for n in player:assert (root/n).read_bytes()==b'player',n
def case(tool, mode='success', expect=2, extra=(), omit=(), *, tag, fields=None,
         mutate_asset=None, raw=None, symlink=False, retry=False, flags=None, asset_name=None, download_tag=None):
    global CASES
    candidate=tag.removeprefix('hwakeye-mod-v')
    target=candidate if re.fullmatch(r'(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)',candidate) and all(int(x)<=2147483647 for x in candidate.split('.')) else '1.0.2'
    with tempfile.TemporaryDirectory(prefix='update fixture ') as temp:
        root=Path(temp);old,new,data=prepare(root,target,extra,omit,symlink,tag,fields,mutate_asset,raw,asset_name,download_tag,mode=='half')
        if mode=='busy':put(root,'update/foreign.txt',b'mine')
        p=run(tool,root,mode)
        assert p.returncode==expect,(mode,tag,extra,omit,p.returncode,p.stderr[-500:])
        if flags is not None:assert p.stdout.strip().splitlines()[-1]==flags.encode(),p.stdout
        if mode=='interrupt':
            p=run(tool,root,'recover');assert p.returncode==0,p.stderr
        if mode in ('look','look-ja') or expect in (3,4,5,6,7):assert not (root/'download-called').exists(),mode
        if mode=='busy':assert (root/'update/foreign.txt').read_bytes()==b'mine'
        else:assert not (root/'update').exists(),(mode,expect)
        applied=expect==0 and mode not in ('look','look-ja','policy')
        check_live(root,old,new,applied)
        if retry:
            put(root,'payload.zip',data);p=run(tool,root,'success')
            assert p.returncode==0,(mode,p.stderr[-500:]);assert not (root/'update').exists()
            check_live(root,old,new,True)
        CASES+=1

def raw_json(meta, change):
    return change(json.dumps(meta)).encode()


def journal_cases(tool,previous,installed,target):
    # Faults occur in the actual transaction core through test-only cutpoints;
    # the old/new files and manifest are independent byte oracles.
    cases=0
    pre=('journal','N','R','D','manifest','exe','before-ready','after-ready','rollback-step')
    post=('committed','cleanup-step','cleanup-journal','cleanup-marker')
    modes=[('cut-'+x,False) for x in pre]+[('partial-'+x,False) for x in ('R','manifest','exe')]+[('cut-'+x,True) for x in post]
    for mode,applied in modes:
        with tempfile.TemporaryDirectory(prefix='update fault ') as temp:
            root=Path(temp);old,new,_=prepare(root,target)
            p=run(tool,root,mode);assert p.returncode==9,(mode,p.returncode,p.stderr[-400:])
            if mode.startswith('partial-'):
                live=(EXE if mode=='partial-exe' else MANIFEST if mode=='partial-manifest' else None)
                if live:
                    assert not (root/live).exists() and (root/'update/old'/live).read_bytes()==old[live] and (root/'update/new'/live).read_bytes()==new[live],mode
                else:
                    assert any(not (root/n).exists() and (root/'update/old'/n).is_file() and (root/'update/new'/n).is_file() for n in old.keys()&new.keys()),mode
            # Run restored/new mapped-version simulation. Version mismatch must
            # exit (2), even though disk recovery succeeded; no normal game use.
            p=run(tool,root,'recover')
            assert p.returncode==(2 if applied else 0),(mode,p.returncode,p.stderr[-400:])
            check_live(root,old,new,applied)
            assert not (root/'update').exists(),mode
            cases+=1
    # A new mapped identity before commit must restore old bytes and request reopen.
    with tempfile.TemporaryDirectory(prefix='update new identity ') as temp:
        root=Path(temp);old,new,_=prepare(root,target)
        assert run(tool,root,'cut-exe').returncode==9
        assert run(tool,root,'recover-new').returncode==2
        check_live(root,old,new,False);assert not (root/'update').exists();cases+=1
    # A new identity with committed marker continues only after complete forward cleanup.
    with tempfile.TemporaryDirectory(prefix='update new committed ') as temp:
        root=Path(temp);old,new,_=prepare(root,target)
        assert run(tool,root,'cut-committed').returncode==9
        assert run(tool,root,'recover-new').returncode==0
        check_live(root,old,new,True);assert not (root/'update').exists();cases+=1
    # Actual interrupted rollback resumes rather than requiring removed backup again.
    with tempfile.TemporaryDirectory(prefix='update interrupted rollback ') as temp:
        root=Path(temp);old,new,_=prepare(root,target)
        assert run(tool,root,'cut-exe').returncode==9
        assert run(tool,root,'recover-cut-rollback-step').returncode==9
        assert run(tool,root,'recover').returncode==0
        check_live(root,old,new,False);cases+=1
    for mode in ('bad-journal','bad-marker','partial-backup-missing','partial-backup-modified','unknown-stage','unknown-live'):
        with tempfile.TemporaryDirectory(prefix='update hold ') as temp:
            root=Path(temp);old,new,_=prepare(root,target)
            crash='partial-exe' if mode.startswith('partial') else 'cut-committed' if mode=='bad-marker' else 'cut-exe'
            assert run(tool,root,crash).returncode==9
            if mode=='bad-journal':(root/'update/swapping').write_bytes(b'bad')
            elif mode=='bad-marker':(root/'update/committed').write_bytes(b'bad')
            elif mode=='partial-backup-missing':(root/'update/old'/EXE).unlink()
            elif mode=='partial-backup-modified':put(root,'update/old/'+EXE,b'bad')
            elif mode=='unknown-stage':put(root,'update/new/unknown.txt',b'unknown')
            else:put(root,'games/sc1jp.json',b'unknown')
            def snapshot():return {p.relative_to(root).as_posix():p.read_bytes() for p in root.rglob('*') if p.is_file()}
            before=snapshot();p=run(tool,root,'recover')
            assert p.returncode==2 and snapshot()==before,(mode,p.returncode)
            cases+=1
    print('PASS:',cases,'actual-core fault cutpoints, partial-replace, identity mismatch, rollback and HOLD recovery')
def ownership_cases(tool,target):
    cases=0
    for mode in ('missing-manifest','modified-extractor','modified-say','modified-parser','modified-python',
                 'modified-abi','missing-managed','modified-removed','modified-unchanged','collision-identical','collision-other',
                 'hardlink','case-alias','file-dir','bootstrap-shadow'):
        with tempfile.TemporaryDirectory(prefix='update ownership ') as temp:
            root=Path(temp);old,new,_=prepare(root,target)
            if mode=='missing-manifest':(root/MANIFEST).unlink()
            elif mode=='modified-extractor':put(root,'converter/update.py',b'bad')
            elif mode=='modified-say':put(root,'converter/say.py',b'bad')
            elif mode=='modified-parser':put(root,'converter/package_manifest.py',b'bad')
            elif mode=='modified-python':put(root,'converter/python/python.exe',b'bad')
            elif mode=='modified-abi':put(root,'converter/python/python312._pth',b'bad')
            elif mode=='missing-managed':(root/'games/sc1jp.json').unlink()
            elif mode=='modified-removed':put(root,'licenses/retired.txt',b'bad')
            elif mode=='modified-unchanged':put(root,'lang/sc1jp.zh-TW.txt',b'bad')
            elif mode.startswith('collision'):put(root,'shaders/new/preset.slangp',new['shaders/new/preset.slangp'] if mode=='collision-identical' else b'other')
            elif mode=='hardlink':os.link(root/'games/sc1jp.json',root/'linked-player')
            elif mode=='case-alias':put(root,'Shaders/new/preset.slangp',b'other')
            elif mode=='file-dir':put(root,'shaders/new',b'file')
            elif mode=='bootstrap-shadow':put(root,'converter/python/zipfile.py',b'bad')
            def snapshot():return {p.relative_to(root).as_posix():p.read_bytes() for p in root.rglob('*') if p.is_file() and p.name not in ('download-called','unpack-called')}
            before=snapshot();p=run(tool,root,'success')
            assert p.returncode==2 and snapshot()==before,(mode,p.returncode,p.stderr[-400:])
            if mode not in ('collision-identical','collision-other','case-alias','file-dir'):
                assert not (root/'unpack-called').exists() and not (root/'download-called').exists(),mode
            assert not (root/'update').exists(),mode;cases+=1
    print('PASS:',cases,'ownership and before-download bootstrap rejection cases')


def stage_cases(tool,target):
    for mode in ('stage-modified','stage-missing','stage-extra','stage-hardlink'):
        with tempfile.TemporaryDirectory(prefix='native stage negative ') as temp:
            root=Path(temp);old,new,_=prepare(root,target)
            p=run(tool,root,mode)
            assert p.returncode==2,(mode,p.returncode,p.stderr[-500:])
            check_live(root,old,new,False)
            assert not (root/'update/swapping').exists() and not (root/'update/old').exists()
            if mode=='stage-extra':assert (root/'update/new/unknown.txt').read_bytes()==b'unknown'
            elif mode=='stage-hardlink':assert os.path.samefile(root/'update/new/games/sc1jp.json',root/'settings.ini')
            else:assert not (root/'update').exists()
    print('PASS: 4 native independent stage rejection cases (bad/missing/unknown/hardlink after extractor success)')


def reparse_cases(tool,target):
    for mode in ('old-bootstrap-junction','new-parent-junction'):
        with tempfile.TemporaryDirectory(prefix='update junction ') as temp:
            root=Path(temp);old,new,_=prepare(root,target)
            if mode=='old-bootstrap-junction':
                link=root/'converter/python';dest=root/'separate-python'
                link.rename(dest)
            else:
                link=root/'shaders';dest=root/'custom'
            # Both target and link are strictly fixture-owned. Remove the link
            # itself non-recursively before TemporaryDirectory removes its root.
            made=subprocess.run(['cmd.exe','/d','/c','mklink','/J',str(link),str(dest)],capture_output=True)
            assert made.returncode==0,made.stderr
            try:
                p=run(tool,root,'success')
                assert p.returncode==2,(mode,p.returncode,p.stderr[-300:])
                check_live(root,old,new,False)
                assert not (root/'update').exists()
                if mode=='old-bootstrap-junction':assert not (root/'download-called').exists() and not (root/'unpack-called').exists()
                assert (root/'custom/mine.txt').read_bytes()==b'player'
            finally:
                os.rmdir(link)
    print('PASS: 2 actual NTFS junction admission negatives, synthetic targets only')


def stale_admission_cases(tool,target):
    # A binary still reporting the old compile-time version must not remain
    # allowed after another process's completed update/recovery. This exercises
    # the same admission gate called under the upgraded native lock.
    for mode in ('committed-recovery','finished-gap','finished-gap-damaged','committed-damaged','same-version-modified'):
        with tempfile.TemporaryDirectory(prefix='stale mapped fixture ') as temp:
            root=Path(temp);old,new,_=prepare(root,target)
            if mode.startswith('committed'):
                assert run(tool,root,'cut-committed').returncode==9
                for p in ('download-called','unpack-called'):(root/p).unlink(missing_ok=True)
                if mode=='committed-damaged':put(root,'games/sc1jp.json',b'damaged')
            elif mode.startswith('finished-gap'):
                for n in old.keys()-new.keys():(root/n).unlink()
                for n,b in new.items():put(root,n,b)
                if mode=='finished-gap-damaged':put(root,'games/sc1jp.json',b'damaged')
            else:put(root,'games/sc1jp.json',b'modified by player')
            snapshot={p.relative_to(root).as_posix():p.read_bytes() for p in root.rglob('*') if p.is_file() and 'update' not in p.relative_to(root).parts}
            p=run(tool,root,'success')
            assert p.returncode==2 and not (root/'download-called').exists() and not (root/'unpack-called').exists(),(mode,p.returncode,p.stderr)
            if mode=='same-version-modified':assert not (root/'admission-refused').exists()
            else:assert (root/'admission-refused').read_text()=='11',(mode,p.stderr)
            assert (root/'update').exists()==(mode=='committed-damaged'),mode
            after={p.relative_to(root).as_posix():p.read_bytes() for p in root.rglob('*') if p.is_file() and 'update' not in p.relative_to(root).parts and p.name!='admission-refused'}
            assert after==snapshot,mode
    print('PASS: 5 stale mapped-version admission regressions (committed cleanup, lock gap, damaged manifest payload, same-version control)')


def mapped_rollback_r3_cases(tool,target):
    # TEST core only. Force the first EXE move refusal, then exercise real
    # unmapped ReplaceFileW or exact synthetic partial/no-progress states.
    # The actual mapped Windows procedure is a separate CP3 gate.
    def start(root,cut='cut-exe'):
        old,new,_=prepare(root,target)
        q=run(tool,root,cut);assert q.returncode==9,(cut,q.returncode,q.stderr)
        assert (root/'update/swapping').is_file() and (root/'update/committed').exists()==(cut=='cut-committed')
        return old,new
    def pending(root,old,new):
        check_live(root,old,new,False)
        assert (root/'update/swapping').is_file() and (root/'update/owned').is_file()
        assert not (root/'update/committed').exists()
        assert (root/'update/new'/EXE).read_bytes()==new[EXE]
        assert not (root/'update/old'/EXE).exists()
    def finish(root,old,new):
        q=run(tool,root,'recover');assert q.returncode==0,(q.returncode,q.stderr)
        check_live(root,old,new,False);assert not (root/'update').exists()
    def snap(root):
        return {p.relative_to(root).as_posix():p.read_bytes() for p in root.rglob('*') if p.is_file() and p.name!='fallback-called'}
    for mode in ('recover-r3-fallback','recover-r3-partial','recover-r3-cut-before-reopen'):
        with tempfile.TemporaryDirectory(prefix='r3 restored ') as temp:
            root=Path(temp);old,new=start(root)
            journal=(root/'update/swapping').read_bytes()
            q=run(tool,root,mode);assert q.returncode==(9 if mode.endswith('before-reopen') else 2),(mode,q.returncode,q.stderr)
            assert (root/'fallback-called').exists()
            pending(root,old,new)
            assert (root/'update/swapping').read_bytes()==journal
            finish(root,old,new)
    # Interrupted after the API and before manifest reverse: no second fallback,
    # restored old entry and exact displaced new are already known transaction state.
    with tempfile.TemporaryDirectory(prefix='r3 replacement cut ') as temp:
        root=Path(temp);old,new=start(root)
        q=run(tool,root,'recover-r3-cut-api');assert q.returncode==9,q.stderr
        assert (root/EXE).read_bytes()==old[EXE] and (root/'update/new'/EXE).read_bytes()==new[EXE]
        assert not (root/'update/old'/EXE).exists()
        assert (root/MANIFEST).read_bytes()==new[MANIFEST]
        assert not (root/'update/committed').exists()
        finish(root,old,new)
    # Existing missing-live branch handles the earlier partial state without a
    # new ReplaceFileW invocation. New running identity still defers cleanup.
    with tempfile.TemporaryDirectory(prefix='r3 existing partial ') as temp:
        root=Path(temp);old,new=start(root)
        (root/EXE).rename(root/'update/new'/EXE)
        assert run(tool,root,'recover-new').returncode==2
        assert not (root/'fallback-called').exists()
        pending(root,old,new);finish(root,old,new)
    # The exact old startup may itself be interrupted during verified cleanup.
    with tempfile.TemporaryDirectory(prefix='r3 cleanup cut ') as temp:
        root=Path(temp);old,new=start(root)
        assert run(tool,root,'recover-r3-fallback').returncode==2
        pending(root,old,new)
        assert run(tool,root,'recover-cut-cleanup-step').returncode==9
        finish(root,old,new)
    for mode in ('no-progress','occupied-exact','occupied-foreign','backup-missing','backup-foreign','live-foreign','non-exe','committed'):
        with tempfile.TemporaryDirectory(prefix='r3 hold ') as temp:
            root=Path(temp);old,new=start(root,'cut-committed' if mode=='committed' else 'cut-exe')
            if mode=='occupied-exact':put(root,'update/new/'+EXE,new[EXE])
            elif mode=='occupied-foreign':put(root,'update/new/'+EXE,b'foreign stage')
            elif mode=='backup-missing':(root/'update/old'/EXE).unlink()
            elif mode=='backup-foreign':put(root,'update/old/'+EXE,b'foreign backup')
            elif mode=='live-foreign':put(root,EXE,b'foreign live')
            before=snap(root)
            q=run(tool,root,'recover-r3-no-progress' if mode=='no-progress' else 'recover-r3-other' if mode=='non-exe' else 'recover-r3-fallback')
            if mode=='committed':
                # Committed path is forward-only and ignores the fallback fault.
                assert q.returncode==0,(mode,q.returncode,q.stderr)
                check_live(root,old,new,True);assert not (root/'update').exists()
                assert not (root/'fallback-called').exists()
            elif mode=='non-exe':
                assert q.returncode==2 and not (root/'fallback-called').exists()
                assert (root/EXE).read_bytes()==old[EXE] and (root/'update/swapping').exists()
                assert not (root/'update/committed').exists()
                finish(root,old,new)
            else:
                assert q.returncode==2 and snap(root)==before,(mode,q.returncode,q.stderr)
                assert (root/'fallback-called').exists()==(mode=='no-progress'),mode
    for mode in ('hardlink-stage','hardlink-backup','junction-stage'):
        with tempfile.TemporaryDirectory(prefix='r3 unsafe path ') as temp:
            root=Path(temp);old,new=start(root)
            junction=None
            if mode=='hardlink-stage':os.link(root/EXE,root/'update/new'/EXE)
            elif mode=='hardlink-backup':os.link(root/'update/old'/EXE,root/'extra-link')
            else:
                junction=root/'update/new';target_dir=root/'separate-stage';junction.rename(target_dir)
                made=subprocess.run(['cmd.exe','/d','/c','mklink','/J',str(junction),str(target_dir)],capture_output=True)
                assert made.returncode==0,made.stderr
            try:
                before=snap(root)
                q=run(tool,root,'recover-r3-fallback')
                assert q.returncode==2 and snap(root)==before and not (root/'fallback-called').exists(),(mode,q.stderr)
            finally:
                if junction:os.rmdir(junction)
    print('PASS: 17 R3 exact mapped-fallback synthetic cases (real unmapped ReplaceFileW, partial, cuts, deferred/reopen, collision/HOLD, hardlinks/junction, non-EXE/committed isolation)')


def structure_and_migration(tool,target):
    import shutil
    for mode in ('old-file-new-dir','old-dir-new-file','case-only','wrong-version'):
        with tempfile.TemporaryDirectory(prefix='update shape ') as temp:
            root=Path(temp);old,new,_=prepare(root,target)
            old.pop(MANIFEST);new.pop(MANIFEST)
            if mode=='old-file-new-dir':old['docs/collision']=b'old';new['docs/collision/info.txt']=b'new'
            elif mode=='old-dir-new-file':old['docs/collision/info.txt']=b'old';new['docs/collision']=b'new'
            elif mode=='case-only':old['docs/Case.txt']=b'old';new['docs/case.txt']=b'new'
            old[MANIFEST]=manifest(INSTALLED,old);new[MANIFEST]=manifest('1.0.3' if mode=='wrong-version' else target,new)
            for n,b in old.items():put(root,n,b)
            z=zip_fixture(new);put(root,'payload.zip',z)
            m=json.loads((root/'release.json').read_text());m['assets'][0].update(size=len(z),digest='sha256:'+sha(z))
            put(root,'release.json',json.dumps(m).encode())
            p=run(tool,root,'success')
            assert p.returncode==2,(mode,p.returncode,p.stderr[-400:])
            for n,b in old.items():assert (root/n).read_bytes()==b,(mode,n)
            for n in player:assert (root/n).read_bytes()==b'player'
            assert not (root/'update').exists()
    # Follow the documented one-time migration on synthetic player files only.
    with tempfile.TemporaryDirectory(prefix='manual migration ') as temp:
        root=Path(temp);prev=root/'old';fresh=root/'fresh';prev.mkdir();fresh.mkdir()
        old,new,_=prepare(prev,target)
        for n,b in new.items():put(fresh,n,b)
        for d in ('games/sc1jp','games/sc2jp','games/scpjp','games/imported','saves'):
            if (prev/d).exists():shutil.copytree(prev/d,fresh/d)
        for n in ('games/sc2jp.blood','games/sc3jp.faces','settings.ini','shader-settings.ini'):
            shutil.copy2(prev/n,fresh/n)
        for n,b in new.items():assert (fresh/n).read_bytes()==b,n
        for n in ('games/sc1jp/Data/a','games/sc2jp/Track2.wav','games/scpjp/Media.txt','games/imported/a',
                  'games/sc2jp.blood','games/sc3jp.faces','saves/SF3.bup','saves/quick/scpjp.state','settings.ini','shader-settings.ini'):
            assert (fresh/n).read_bytes()==b'player',n
        assert not (fresh/'converter/player.py').exists() and (prev/'converter/player.py').read_bytes()==b'player'
        assert not (fresh/'games/sc3jp.stage-X').exists() and not (fresh/'games/sc1jp.rollback').exists()
        assert not (fresh/'update').exists()
    print('PASS: 4 cross-manifest topology/version conflicts, 1 documented manual migration (synthetic files)')


def main():
    global CASES, INSTALLED
    if not __debug__: sys.exit('assertions required')
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('tool',type=Path)
    ap.add_argument('--core-version', choices=CORE_FIXTURES, default='1.0.1',
                    help='installed version compiled into the synthetic Windows test tool')
    args=ap.parse_args()
    tool=args.tool.resolve(strict=True)
    installed = args.core_version
    INSTALLED=installed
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
    for n in ('インストールガイド.txt','converter/python/python313._pth','converter/say.py',
              'licenses/font-galmuri.txt','lang/sc2jp.zh-TW.txt',EXE):
        c(omit=(n,))
    c(symlink=True)
    print('PASS:',CASES,'isolated synthetic source, version, metadata, full inventory, digest, transfer, cancellation, retry, recovery and protected-path cases')
    journal_cases(tool,previous,installed,target)
    ownership_cases(tool,target)
    structure_and_migration(tool,target)
    stage_cases(tool,target)
    reparse_cases(tool,target)
    stale_admission_cases(tool,target)
    mapped_rollback_r3_cases(tool,target)


if __name__=='__main__': main()
