"""Open a verified release into a new staging folder: python update.py ZIP FOLDER.
Only the program's files are permitted; never extract into a player's installation.
Keep the managed inventory in sync with runtime/native/update.cpp (also used for crash recovery).
"""
import os, re, stat, sys, zipfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from say import say
TOP = 'SF3-PC-Origin/'
REQUIRED = set('SF3-PC-Origin.exe 使用說明.txt 安裝說明.txt 使い方.txt インストールガイド.txt 授權.txt ライセンス.txt lang/font12-OFL.txt lang/font12.bin games/portraits.json'.split())
for title in ('sc1jp', 'sc2jp', 'sc3jp', 'scpjp'):
    REQUIRED.update(('games/' + title + '.json', 'lang/' + title + '.zh-TW.txt'))
REQUIRED.update('converter/' + name + '.py' for name in 'convert analyze emit native isa image media faces blood portraits update say'.split())
REQUIRED.update('licenses/' + name for name in ('SF3-PC-Origin.txt saturn-recomp.txt saturn-recomp-third-party.txt musashi.txt softfloat.txt '
                                               'font-ark-pixel-OFL.txt font-cubic-11-OFL.txt font-galmuri.txt sfiii-native.txt').split())
REQUIRED.update('converter/python/' + name for name in 'python.exe python3.dll LICENSE.txt'.split())
FILES = REQUIRED | {'converter/python/' + name for name in ('vcruntime140.dll', 'vcruntime140_1.dll')}
FILES.update('converter/python/' + name + '.pyd' for name in '_socket select _multiprocessing _queue _overlapped _asyncio _ctypes unicodedata'.split())
PYTHON = re.compile(r'converter/python/(python3[0-9]{1,2})\.(dll|zip|_pth)')


def managed(name):
    return name in FILES or PYTHON.fullmatch(name) or re.fullmatch(r'converter/python/libffi[-0-9]*\.dll', name)


def complete(names):
    parts = {}
    for name in names:
        match = PYTHON.fullmatch(name)
        if match:
            parts.setdefault(match[1], set()).add(match[2])
    return REQUIRED <= names and len(parts) == 1 and next(iter(parts.values())) == {'dll', 'zip', '_pth'}


def main(path, to):
    with zipfile.ZipFile(path) as z:
        entries = z.infolist()
        files = [i for i in entries if not i.is_dir()]
        if not files or len(entries) > 256 or len(files) > 128 or sum(i.file_size for i in files) > 300 << 20:
            return say('更新檔的內容不對：太大了', '更新ファイルの内容が正しくありません：大きすぎます')
        names = {i.filename[len(TOP):] for i in files}
        if not all(managed(n) for n in names) or not complete(names):
            return say('更新檔不完整', '更新ファイルが不完全です')
        allowed_dirs = {TOP}
        for name in names:
            parts = name.split('/')
            allowed_dirs.update(TOP + '/'.join(parts[:n]) + '/' for n in range(1, len(parts)))
        seen = set()
        for i in entries:
            mode = stat.S_IFMT(i.external_attr >> 16)
            name = i.filename
            is_dir = i.is_dir()
            # Directory records are never extracted. Accept only real ancestors
            # and reject duplicate/file-dir aliases, Windows reparse attributes,
            # links and other non-regular modes before even creating staging.
            if (i.orig_filename != name or not name.startswith(TOP)
                    or (is_dir and (name not in allowed_dirs or i.file_size or mode not in (0, stat.S_IFDIR)))
                    or (not is_dir and (not managed(name[len(TOP):]) or mode not in (0, stat.S_IFREG)))
                    or (i.create_system == 0 and i.external_attr & 0x400)
                    or name.rstrip('/').casefold() in seen):
                return say('更新檔的內容不對：', '更新ファイルの内容が正しくありません：') + name
            seen.add(name.rstrip('/').casefold())
        # All extraction paths come from the validated names. Explicit directory
        # entries are not extracted. The native caller checks the entire stage
        # for reparses and checks file digests before moving anything.
        os.mkdir(to)
        for n, i in enumerate(files):
            f = os.path.join(to, i.filename[len(TOP):])
            os.makedirs(os.path.dirname(f), exist_ok=True)
            with z.open(i) as a, open(f, 'xb') as b:
                while d := a.read(1 << 20):
                    b.write(d)
            print('PROGRESS', (n + 1) * 100 // len(files), flush=True)


if __name__ == '__main__':
    try:
        said = main(*sys.argv[1:3])
    except (TypeError, OSError, zipfile.BadZipFile, RuntimeError, EOFError) as e:
        said = say('無法解開更新檔（%s）', '更新ファイルを展開できません（%s）') % e
    if said:
        print('ERROR', said)
        sys.exit(1)
