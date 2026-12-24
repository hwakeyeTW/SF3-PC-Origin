"""The redrawn portraits of the Premium Disc for scenario 3, from the player's own discs:
    python converter/faces.py SCENARIO3.cue PREMIUM.cue OUT.faces
    python converter/faces.py --local SCENARIO3/Media.txt PREMIUM/Media.txt OUT.faces
--check-local compares a generated OUT.faces without writing anything.
OUT is like lang/*.pic (pictures.py) with the file's new size behind the old one; nothing of it is to be given away."""
import hashlib, json, os, re, struct, sys, zlib
from pathlib import Path
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import image, media, portraits
HERE = os.path.dirname(os.path.abspath(__file__))


def build_faces(op, read_sc3, read_pd):
    new = portraits.build(op, read_sc3, read_pd)
    b = b''
    for f, n in sorted(new.items()):
        o = read_sc3(f)
        if (len(n) + 2047) // 2048 > (len(o) + 2047) // 2048:
            raise portraits.PortraitError('重繪頭像超出原磁區：' + f)
        runs, m = [], max(len(o), len(n))
        x, y = o.ljust(m, b'\0'), n.ljust(m, b'\0')
        for i in range(0, m, 16):
            if x[i:i + 16] != y[i:i + 16]:
                if runs and runs[-1][1] == i: runs[-1][1] = min(i + 16, m)
                else: runs.append([i, min(i + 16, m)])
        k = f.encode()
        b += struct.pack('<I', len(k)) + k + struct.pack('<IIII', len(o), len(n), zlib.crc32(o), len(runs)) + b''.join(struct.pack('<II', s, e - s) + y[s:e] for s, e in runs)
    return b


def imported_reader(manifest, game_id):
    """Only the active stable or compatible legacy Data entries, by exact ISO names."""
    manifest = Path(manifest).resolve()
    generation = manifest.parent
    root = generation.parent
    product, version, _, _ = media.TITLES[game_id]
    # Known Windows path segments are case-insensitive; the identity and
    # ISO-relative Data map stay exact. Mixed stable/legacy pairs are valid
    # only in the same installation and only when no stable root supersedes it.
    stable = generation.name.casefold() == game_id.casefold() and root.name.casefold() == 'games'
    if stable:
        games = root
    else:
        games = root.parent.parent.parent
    if (manifest.name.casefold() != 'media.txt' or not (stable or (
            root.name.casefold() == version.casefold() and root.parent.name.casefold() == game_id.casefold() and
            root.parent.parent.name.casefold() == 'imported' and games.name.casefold() == 'games' and
            not media.present(games / game_id) and not media.present(games / (game_id + '.rollback')) and
            re.fullmatch(r'[0-9a-f]{32}', generation.name) and
            re.fullmatch(generation.name + r'(?:\r?\n)?', (root / 'current.txt').read_text(encoding='ascii'))))):
        raise image.DiscError('重繪頭像需要目前有效的匯入資料')
    lines = manifest.read_text(encoding='ascii').splitlines()
    header = lines[0].split() if lines else []
    if (len(header) != 7 or header[:3] != ['SF3MEDIA1', product, version] or lines[-1] != 'END' or
            not re.fullmatch(r'[0-9a-f]{64}', header[-1])):
        raise image.DiscError('重繪頭像的媒體身份不符')
    program = generation / (game_id + '.sf3')
    if program.resolve().parent != generation:
        raise image.DiscError('匯入程式超出世代目錄')
    with program.open('rb') as f:
        if hashlib.file_digest(f, 'sha256').hexdigest() != header[-1]:
            raise image.DiscError('匯入程式與媒體不符')
    data_root = (generation / 'Data').resolve()
    if not data_root.is_relative_to(generation):
        raise image.DiscError('匯入檔案超出世代目錄')
    files, seen = {}, set()
    for line in lines[1:-1]:
        if not line.startswith('D '):
            continue
        fields = line.split(maxsplit=3)
        if len(fields) != 4 or not fields[3].startswith('Data/'):
            raise image.DiscError('匯入檔案映射不完整')
        name = fields[3][4:]      # ISO name, with the leading slash
        parts = name[1:].split('/')
        if (not name.startswith('/') or any(p in ('', '.', '..') for p in parts) or
                '\\' in name or ':' in name or name.upper() in seen):
            raise image.DiscError('匯入檔案名稱不合法')
        seen.add(name.upper())
        files[name] = (parts, int(fields[2]))
    def read(path):
        if path not in files:
            raise image.DiscError('找不到重繪頭像所需匯入檔案：' + path)
        parts, size = files[path]
        target = data_root.joinpath(*parts).resolve()
        if not target.is_relative_to(data_root) or target.stat().st_size != size or size < 0:
            raise image.DiscError('重繪頭像的匯入檔案不完整')
        b = target.read_bytes()
        if len(b) != size:
            raise image.DiscError('重繪頭像的匯入檔案讀取失敗')
        return b
    return read, games


def local_readers(manifest3, manifestp):
    a, root3 = imported_reader(manifest3, 'sc3jp')
    p, rootp = imported_reader(manifestp, 'scpjp')
    if root3 != rootp:
        raise image.DiscError('兩片媒體必須屬於同一套匯入安裝')
    return a, p


def local_faces(manifest3, manifestp, op):
    return build_faces(op, *local_readers(manifest3, manifestp))


def verify_faces(op, read_sc3, read_pd, data):
    # Start-up validation needs only the fixed portrait inputs and the saved
    # differences. Reconstruct the candidate outputs and check the existing
    # SHA1 contract, without redoing palette mapping/compression or writing.
    for path, digest in op['src_sha1'].items():
        if portraits.sha1(read_pd(path)) != digest:
            raise portraits.PortraitError('特典光碟的頭像檔和預期不同')
    expected = {}
    for path, digest in op['dst_sha1'].items():
        old = read_sc3(path)
        if portraits.sha1(old) == op['out_sha1'][path]:
            continue
        if portraits.sha1(old) != digest:
            raise portraits.PortraitError('第三部的頭像檔不是可辨識的版本')
        expected[path] = old
    if not expected or not data:
        raise image.DiscError('沒有適用於現用匯入媒體的重繪頭像')
    pos = 0
    def take(size):
        nonlocal pos
        if size > len(data) - pos:
            raise image.DiscError('重繪頭像差異不完整')
        block = data[pos:pos+size]
        pos += size
        return block
    def word():
        return struct.unpack('<I', take(4))[0]
    while pos < len(data):
        n = word()
        if not 0 < n <= 200:
            raise image.DiscError('重繪頭像名稱不合法')
        name = take(n).decode('ascii')
        if name not in expected:
            raise image.DiscError('重繪頭像與現用匯入媒體不符')
        old = expected.pop(name)
        size, now, crc, count = struct.unpack('<IIII', take(16))
        if size != len(old) or crc != zlib.crc32(old) or now > (size + 2047) // 2048 * 2048:
            raise image.DiscError('重繪頭像尺寸或原始檔案不符')
        result = bytearray(old.ljust(max(size, now), b'\0'))
        last = 0
        for _ in range(count):
            at, length = struct.unpack('<II', take(8))
            if not length or at < last or at + length > len(result):
                raise image.DiscError('重繪頭像差異超出原磁區')
            last = at + length
            result[at:last] = take(length)
        if portraits.sha1(result[:now]) != op['out_sha1'][name] or any(result[now:]):
            raise image.DiscError('重繪頭像產物和預期不同')
    if expected:
        raise image.DiscError('重繪頭像差異缺少必要檔案')


def write_faces(out, data):
    out = Path(out)
    if out.is_file() and out.read_bytes() == data:
        return                         # the same content works across generations
    out.parent.mkdir(parents=True, exist_ok=True)
    temp = out.with_name(out.name + '.new')
    temp.write_bytes(data)
    os.replace(temp, out)


def settings():
    with open(os.path.join(HERE, '..', 'games', 'portraits.json'), encoding='utf-8') as f:
        return json.load(f)


def main(cue3, cuep, out):
    a, p = image.Disc(cue3), image.Disc(cuep)
    try:
        if a.ident()[0] != 'GS-9203': raise image.DiscError('需要第三部的光碟')
        if p.ident()[0] != '6106979': raise image.DiscError('這不是特典光碟（Premium Disc）')
        data = build_faces(settings(), a.read, p.read)
    finally:
        a.f.close(); p.f.close()
    write_faces(out, data)
    print(len(data) >> 10, 'KB')


def local_main(manifest3, manifestp, out, verify=False, op=None):
    op = settings() if op is None else op
    if verify:
        data = Path(out).read_bytes()
        verify_faces(op, *local_readers(manifest3, manifestp), data)
    else:
        data = local_faces(manifest3, manifestp, op)
        if not data:
            raise image.DiscError('沒有適用於現用匯入媒體的重繪頭像')
        write_faces(out, data)
    print(len(data) >> 10, 'KB')


if __name__ == '__main__':
    try:
        if sys.argv[1:2] in (['--local'], ['--check-local']):
            local_main(*sys.argv[2:], verify=sys.argv[1] == '--check-local')
        else:
            main(*sys.argv[1:])
    except (image.DiscError, portraits.PortraitError, OSError, ValueError) as e:
        sys.exit('ERROR ' + str(e))
