"""Opens a downloaded release into a folder:  python update.py ZIP FOLDER
Only what belongs to the program comes out: a release never holds anything of the player's or of a disc, and one that did would
be refused whole."""
import os, re, stat, sys, zipfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from say import say
TOP = 'SF3-PC-Origin/'
FILES = set('SF3-PC-Origin.exe 使用說明.txt 安裝說明.txt 使い方.txt 授權.txt ライセンス.txt lang/font12-OFL.txt lang/font12.bin games/portraits.json'.split())
for title in ('sc1jp', 'sc2jp', 'sc3jp', 'scpjp'):
    FILES.update(('games/' + title + '.json', 'lang/' + title + '.zh-TW.txt'))
FILES.update('converter/' + name + '.py' for name in 'convert analyze emit native isa image media faces blood portraits update say'.split())
FILES.update('licenses/' + name for name in ('SF3-PC-Origin.txt saturn-recomp.txt saturn-recomp-third-party.txt musashi.txt softfloat.txt '
                                             'font-ark-pixel-OFL.txt font-cubic-11-OFL.txt font-galmuri.txt sfiii-native.txt').split())
FILES.update('converter/python/' + name for name in 'python.exe python3.dll vcruntime140.dll vcruntime140_1.dll LICENSE.txt'.split())
FILES.update('converter/python/' + name + '.pyd' for name in '_socket select _multiprocessing _queue _overlapped _asyncio _ctypes unicodedata'.split())


def managed(name):
    return name in FILES or re.fullmatch(r'converter/python/(?:python3[0-9]{1,2}\.(?:dll|zip|_pth)|libffi[-0-9]*\.dll)', name)


def journal(path):
    with open(path, encoding='utf8') as f:
        rows = f.read().splitlines()[1:]
    if not rows or any(r[:2] not in ('R ', 'N ') or not managed(r[2:]) for r in rows):
        return 'Invalid update journal'


def main(path, to):
    with zipfile.ZipFile(path) as z:
        files = [i for i in z.infolist() if not i.is_dir()]
        if sum(i.file_size for i in files) > 300 << 20: return say('更新檔的內容不對：太大了', '更新ファイルの内容が正しくありません：大きすぎます')
        seen = set()
        for i in files:
            if (i.orig_filename != i.filename or not i.filename.startswith(TOP) or not managed(i.filename[len(TOP):])
                    or stat.S_ISLNK(i.external_attr >> 16) or i.filename.casefold() in seen):
                return say('更新檔的內容不對：', '更新ファイルの内容が正しくありません：') + i.filename
            seen.add(i.filename.casefold())
        names = {i.filename[len(TOP):] for i in files}
        if not {'SF3-PC-Origin.exe', 'converter/convert.py', 'converter/update.py', 'converter/python/python.exe'} <= names: return say('更新檔不完整', '更新ファイルが不完全です')
        os.mkdir(to)  # only a new staging directory; never unpack over an installation
        for n, i in enumerate(files):
            f = os.path.join(to, i.filename[len(TOP):])
            os.makedirs(os.path.dirname(f), exist_ok=True)
            with z.open(i) as a, open(f, 'xb') as b:            # reading it to its end checks its CRC
                while d := a.read(1 << 20): b.write(d)
            print('PROGRESS', (n + 1) * 100 // len(files), flush=True)


if __name__ == '__main__':
    try: said = journal(sys.argv[2]) if sys.argv[1] == '--journal' else main(*sys.argv[1:3])
    except (OSError, zipfile.BadZipFile, RuntimeError, EOFError) as e: said = say('無法解開更新檔（%s）', '更新ファイルを展開できません（%s）') % e
    if said: print('ERROR', said); sys.exit(1)
