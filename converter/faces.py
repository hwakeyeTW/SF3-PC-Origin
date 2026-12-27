"""The redrawn portraits of the Premium Disc for scenario 3, from the player's own discs:
    python converter/faces.py SCENARIO3.cue PREMIUM.cue OUT.faces
    python converter/faces.py --local SCENARIO3/Media.txt PREMIUM/Media.txt OUT.faces
--check-local compares a generated OUT.faces without writing anything.
OUT is like lang/*.pic (pictures.py) with the file's new size behind the old one; nothing of it is to be given away."""
import json, os, struct, sys, zlib
from pathlib import Path
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import image, media, portraits
from say import say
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


def local_readers(manifest3, manifestp):
    a = media.ImportedDisc(manifest3, ('sc3jp',))
    p = media.ImportedDisc(manifestp, ('scpjp',))
    if a.games != p.games:
        raise image.DiscError(say('兩片媒體必須屬於同一套匯入安裝', '同じインストール先のディスクを選んでください'))
    return a.read, p.read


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
        if a.ident()[0] != 'GS-9203': raise image.DiscError(say('需要第三部的光碟', 'シナリオ3のディスクが必要です'))
        if p.ident()[0] != '6106979': raise image.DiscError(say('這不是特典光碟（Premium Disc）', 'プレミアムディスクではありません'))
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
    except (image.DiscError, portraits.PortraitError, OSError, ValueError, struct.error) as e:
        sys.exit('ERROR ' + str(e))
