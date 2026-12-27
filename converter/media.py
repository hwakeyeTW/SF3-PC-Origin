"""Export the original files and interleaved PCM; keep just the sector framing
and ISO bytes outside file extents needed to reproduce CD block reads."""
import binascii, hashlib, json, os, re, shutil, struct, wave
from pathlib import Path
from image import Disc, DiscError, text_of
from say import say


# The four supported settings are fixed; convert.py still checks the actual
# selected SH-2 program CRC. No other title is admitted merely by recognizing IP.
TITLES = {
    'sc1jp': ('GS-9175', 'V1.006', 1, '47859240'),
    'sc2jp': ('GS-9188', 'V1.003', 2, '3904CE3C'),
    'sc3jp': ('GS-9203', 'V1.001', 3, 'E6E328B1'),
    'scpjp': ('6106979', 'V1.000', 4, 'C4D1595D'),
}


def expected_title(game_id):
    product, version, scenario, _ = TITLES[game_id]
    name = 'Premium Disc' if game_id == 'scpjp' else 'Scenario %d' % scenario
    return 'Shining Force III %s (Japan) %s %s' % (name, product, version)


def present(path):
    return os.path.lexists(path)


def reparse(path):
    try:
        return path.is_symlink() or bool(getattr(path.lstat(), 'st_file_attributes', 0) & 0x400)
    except FileNotFoundError:
        return False


def remove_replaced(back):
    # Check directory entries before descending; never traverse a reparse
    # point while retiring the exact newly-created rollback.
    try:
        pending = [back]
        while pending:
            p = pending.pop()
            if reparse(p):
                return
            if p.is_dir():
                pending.extend(p.iterdir())
        shutil.rmtree(back)
    except OSError:
        pass


def import_root(root, game_id):
    # Known official title directories must never be used by a different
    # title. Old official layouts are read/migrated, not created again.
    root = Path(os.path.abspath(root))
    root = root.parent.resolve() / root.name
    product, version, _, _ = TITLES[game_id]
    parts = tuple(part.casefold() for part in root.parts)
    for i in range(len(parts)-1):
        if parts[i] == 'games':
            check(parts[i+1] != 'imported', '舊匯入目錄請由作品選擇畫面移轉，或使用新版匯入目錄')
            if i + 2 < len(parts):
                check(parts[i+1] not in TITLES and not any(
                    parts[i+1].startswith(t + '.stage-') or parts[i+1] == t + '.rollback' for t in TITLES),
                    '不可將匯入目錄設在其他匯入資料內')
    if parts[-2:-1] == ('games',):
        check(parts[-1] == game_id.casefold(), '匯入目錄與指定作品不符')
    check(not reparse(root), '不可取代連結的匯入目錄')
    # Custom roots remain supported. A clearly identified other-title
    # installation cannot be replaced, including the old marker layout.
    manifests = [root / 'Media.txt']
    try:
        with (root / 'current.txt').open('rb') as f:
            marker = f.read(36)
        if re.fullmatch(br'[0-9a-f]{32}(?:\r?\n)?', marker):
            manifests.append(root / marker[:32].decode('ascii') / 'Media.txt')
    except FileNotFoundError:
        pass
    known = {(p.encode('ascii'), v.encode('ascii')) for p, v, _, _ in TITLES.values()}
    for manifest in manifests:
        try:
            with manifest.open('rb') as f:
                header = f.readline(512).split()
            if len(header) == 7 and header[0] == b'SF3MEDIA1':
                existing = tuple(header[1:3])
                check(existing not in known or existing == (product.encode('ascii'), version.encode('ascii')),
                      '匯入目錄已有其他作品的現用媒體，請選擇不同目錄')
        except FileNotFoundError:
            pass
    return root


def program_digest(program, game_id):
    """Check the native program identity and body CRC before pairing it."""
    product, version, scenario, _ = TITLES[game_id]
    with program.open('rb') as f:
        magic = f.read(8)
        crc, head, code, actual = struct.unpack('<4I', f.read(16))
        check(magic == b'SF3NAT01' and head + code + 20 == program.stat().st_size and
              head >= 4 and actual == scenario)
        left = head - 4
        for text in (product, version, expected_title(game_id), game_id):
            want = text.encode()
            n, = struct.unpack('<I', f.read(4))
            check(n == len(want) and n <= left - 4 and f.read(n) == want)
            left -= 4 + n
        f.seek(0)
        digest = hashlib.sha256(f.read(12))
        actual_crc = 0
        while block := f.read(65536):
            digest.update(block)
            actual_crc = binascii.crc32(block, actual_crc)
        check(actual_crc == crc)
        return digest.hexdigest()


def verify_export(out, game_id):
    """Verify the completed exporter output before direct CLI publication.
    The Launcher also validates it with the actual C++ media reader."""
    product, version, _, _ = TITLES[game_id]
    try:
        lines = (out / 'Media.txt').read_text(encoding='ascii').splitlines()
        header = lines[0].split()
        check(len(header) == 7 and header[:3] == ['SF3MEDIA1', product, version] and lines[-1] == 'END')
        width, count = map(int, header[4:6])
        program = out / (game_id + '.sf3')
        check(program_digest(program, game_id) == header[-1], '匯入程式與媒體不符')
        meta_size = (out / 'Meta.dat').stat().st_size
        check(width in (2048,2352) and count > 0)
        if width == 2352:
            check((out / 'Raw.dat').stat().st_size == count * 304)
        end = 0
        for line in lines[1:-1]:
            fields = line.split(maxsplit=3)
            if fields[0] == 'D':
                size, name = int(fields[2]), fields[3]
                data = (out / name).resolve()
                check(name.startswith('Data/') and data.is_relative_to((out / 'Data').resolve()) and
                      data.stat().st_size == size)
            elif fields[0] == 'M':
                size, offset = map(int, fields[2:4])
                check(size > 0 and offset == end)
                end += size
            elif fields[0] == 'A':
                size, name = int(fields[2]), fields[3]
                f = out / name
                check(f.parent == out and f.stat().st_size == 44 + size * 2352)
                with wave.open(str(f), 'rb') as wav:
                    check((wav.getnchannels(), wav.getsampwidth(), wav.getframerate(), wav.getnframes()) ==
                          (2, 2, 44100, size * 588))
            else:
                check(fields[0] == 'T')
        check(end == meta_size)
    except (OSError, ValueError, IndexError, struct.error, wave.Error) as e:
        raise DiscError('匯入暫存資料不完整') from e


def replace_directory(root, stage, game_id, replace):
    # Only sibling paths generated by this conversion are involved.
    back = root.with_name(root.name + '.rollback')
    check(not present(back), '已有保留的匯入備份，請先確認')
    old = present(root)
    check(not old or replace, '重新匯入必須明示 --replace')
    old_verified = False
    if old:
        check(root.is_dir() and not reparse(root), '匯入目錄無法取代')
        try:
            verify_export(root, game_id)
            old_verified = True
        except DiscError:
            pass                         # keep an unrecognized old backup
        root.rename(back)                # a running reader holds this name
    try:
        stage.rename(root)
        try:
            verify_export(root, game_id)
        except Exception:
            if not present(stage):
                root.rename(stage)
            raise
    except Exception:
        if old and not present(root):
            back.rename(root)
        raise
    if old_verified:
        # Only the verified backup created by this explicitly confirmed
        # replacement. Keep a damaged/unrecognized root for the user.
        remove_replaced(back)            # leave any leftover backup for the user

def identify(disc):
    ip = disc.sec(0)
    for game_id, (product, version, _, _) in TITLES.items():
        if ip[:16] == b'SEGA SEGASATURN ' and ip[32:48] == (product.ljust(10) + version).encode('ascii'):
            return game_id
    raise DiscError('需要受支援的日版原盤')


def check(ok, message='不支援或不完整的 CUE 音軌配置'):
    if not ok:
        raise DiscError(message)


def frames(s):
    check(re.fullmatch(r'\d{1,3}:[0-5]\d:[0-7]\d', s))
    m, sec, f = map(int, s.split(':'))
    check(f < 75)
    return (60*m + sec)*75 + f


def layout(cue):
    """Return data length, leadout and (file, first, count, FAD, INDEX 01 FAD) per WAV."""
    groups, track = [], None
    for line in text_of(cue).splitlines():
        fields = line.split()
        if not fields or fields[0] in ('REM', 'CATALOG', 'TITLE', 'PERFORMER', 'FLAGS', 'ISRC'):
            continue
        if fields[0] == 'FILE':
            m = re.fullmatch(r'\s*FILE\s+"(.+)"\s+BINARY\s*', line)
            check(m)
            groups.append((Path(cue).parent / m[1], []))
            track = None
        elif fields[0] == 'TRACK':
            check(groups and len(fields) == 3 and fields[1].isdigit())
            track = dict(num=int(fields[1]), mode=fields[2])
            groups[-1][1].append(track)
        elif fields[0] == 'INDEX':
            check(track and len(fields) == 3 and fields[1] in ('0', '00', '1', '01'))
            idx = int(fields[1])
            check(idx not in track)
            track[idx] = frames(fields[2])
        elif fields[0] == 'PREGAP':
            check(track and len(fields) == 2 and 'gap' not in track)
            track['gap'] = frames(fields[1])
        else:
            raise DiscError('不支援的 CUE 指令：' + fields[0])

    audio, fad, data = [], 150, 0
    for i, (path, tracks) in enumerate(groups):
        check(tracks and all(1 in t for t in tracks))
        width = 2352
        if not i:
            t = tracks[0]
            check(t['num'] == 1 and t[1] == 0 and not t.get('gap') and t['mode'] in ('MODE1/2048', 'MODE1/2352'))
            width = int(t['mode'][6:])
            check(width == 2352 or len(tracks) == 1)
        sectors, rem = divmod(path.stat().st_size, width)
        check(not rem and sectors)
        starts = [0] + [t.get(0, t[1]) for t in tracks[1:]] + [sectors]
        for t, start, end in zip(tracks, starts, starts[1:]):
            check(start <= t.get(0, t[1]) <= t[1] < end)
            if not data:
                data = end
            else:
                check(t['num'] == len(audio)+2 <= 99 and t['mode'] == 'AUDIO')
                # Like cdrom.cpp, a PREGAP splits a BIN only at a nonzero INDEX 01.
                if t.get('gap') and t[1]:
                    check(t[1] == start)
                    fad += t['gap']
                audio.append((path, start, end-start, fad, fad+t[1]-start))
            fad += end-start
    check(audio and fad <= 450000, '需要包含完整音軌的原盤映像')
    return data, fad, audio


def copy_audio(out, audio, lines):
    for num, (path, first, count, fad, index) in enumerate(audio, 2):
        name = 'Track%d.wav' % num
        lines.append('A %d %d %s' % (fad, count, name))
        with path.open('rb') as source, wave.open(str(out / name), 'wb') as wav:
            wav.setparams((2, 2, 44100, count*588, 'NONE', 'not compressed'))
            source.seek(first*2352)
            for i in range(0, count, 256):
                size = min(count-i, 256)*2352
                block = source.read(size)
                check(len(block) == size, '音軌讀取失敗')
                wav.writeframesraw(block)


def copy_data(out, disc, count, audio, lines):
    used = [0]*count
    def reserve(lba, size, is_dir=False):
        check(lba + (size+2047)//2048 <= count, '光碟檔案超出資料軌')
        for i in range(lba, lba + (size+2047)//2048):
            check(not used[i], '不支援重疊的光碟檔案')
            used[i] = -1 if is_dir else min(size, 2048)
            size -= 2048

    for lba, size in disc.directories.items():
        reserve(lba, size, True)
    for path, (lba, size) in disc.files.items():
        # The four supported discs have a CDDA2 reference into audio INDEX 01.
        # Only this bounded reference is exempt; ordinary files are extracted.
        if path == '/CDDA2' and lba+150 == audio[0][4]:
            check(size <= (audio[0][3]+audio[0][2]-audio[0][4])*2048)
            continue
        reserve(lba, size)
        name = 'Data' + path
        lines.append('D %d %d %s' % (lba+150, size, name))
        dest = out / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        with dest.open('xb') as f:
            for off in range(0, size, 256*2048):
                n = min(size-off, 256*2048)
                f.write(disc.sec(lba+off//2048, (n+2047)//2048)[:n])

    # All-zero padding is implicit. Directory records (including order),
    # IP, path tables and nonzero padding remain byte-for-byte as read.
    disc.f.seek(0)
    with (out / 'Meta.dat').open('xb') as meta:
        raw = (out / 'Raw.dat').open('xb') if disc.skip else None
        try:
            for i, length in enumerate(used):
                sec = disc.f.read(disc.size)
                check(len(sec) == disc.size, '光碟資料讀取失敗')
                if raw:
                    raw.write(sec[:16] + sec[2064:])
                if length < 2048:
                    tail = sec[disc.skip+max(length, 0):disc.skip+2048]
                    if tail.strip(b'\0'):
                        lines.append('M %d %d %d' % (150+i, len(tail), meta.tell()))
                        meta.write(tail)
            check(meta.tell() <= max(256*2048, count*1024), '光碟非檔案資料過多')
        finally:
            if raw:
                raw.close()


def export(cue, out, disc=None, game_id=None):
    out = Path(out)
    disc = disc or Disc(cue, strict=True)
    actual = identify(disc)
    check(game_id is None or actual == game_id, '光碟與指定作品不符')
    game_id = actual
    product, version, _, _ = TITLES[game_id]
    count, leadout, audio = layout(cue)
    pvd = disc.sec(16)
    check(pvd[:7] == b'\1CD001\1' and pvd[128:132] == bytes([0, 8, 8, 0]) and
          16 < int.from_bytes(pvd[80:84], 'little') <= leadout-150, '光碟檔案系統不完整')
    with (out / (game_id + '.sf3')).open('rb') as f:
        digest = hashlib.file_digest(f, 'sha256').hexdigest()
    lines = ['SF3MEDIA1 %s %s %d %d %d %s' % (product, version, leadout, disc.size, count, digest), 'T 1 150 0']
    lines.extend('T %d %d 1' % (n, t[4]) for n, t in enumerate(audio, 2))
    copy_data(out, disc, count, audio, lines)
    copy_audio(out, audio, lines)
    with (out / 'Media.txt').open('x', encoding='ascii', newline='\n') as f:
        f.write('\n'.join(lines) + '\nEND\n')


def configured_title(gamefile):
    with open(gamefile, encoding='utf-8') as f:
        game = json.load(f)
    game_id = game['id']
    check(game_id in TITLES and (game.get('product'), game.get('version'), game.get('scenario'), game.get('sum')) ==
          TITLES[game_id] and game.get('title') == expected_title(game_id), '需要受支援的日版設定檔')
    return game_id


def install(gamefile, cue, mode, root, convert, replace=False):
    """A complete sibling stage is verified before a stable directory is
    published. --stage leaves publication and cancellation to the Launcher."""
    game_id = configured_title(gamefile)
    root = import_root(root, game_id)
    back = root.with_name(root.name + '.rollback')
    check(not present(back), '已有保留的匯入備份，請先由作品選擇畫面確認')
    if mode == '--media':
        legacy = root.parent / 'imported' / game_id / TITLES[game_id][1] / 'current.txt'
        had_legacy = root.parent.name.casefold() == 'games' and present(legacy)
        check(replace or not (present(root) or had_legacy), '重新匯入必須明示 --replace')
    disc = Disc(cue, strict=True)
    try:
        check(identify(disc) == game_id, '光碟與指定作品不符')
        _, _, audio = layout(cue)
        sources = {Path(cue), Path(disc.f.name), *(track[0] for track in audio)}
        def snapshot():
            return [(s.st_size, s.st_mtime_ns) for s in (p.stat() for p in sources)]
        initial = snapshot()
        generation = os.urandom(16).hex()
        out = root.with_name(root.name + '.stage-' + generation)
        out.mkdir(parents=True)
        try:
            convert(gamefile, cue, str(out / (game_id + '.sf3')), disc=disc)
            export(cue, out, disc, game_id)
            check(snapshot() == initial, '匯入時來源檔案已變更，請重試')
            verify_export(out, game_id)
            if mode == '--stage':
                print('STAGED ' + generation, flush=True)
            else:
                replace_directory(root, out, game_id, replace)
        except Exception:
            # Only our newly-created sibling, never a live or rollback root.
            if present(out):
                shutil.rmtree(out, ignore_errors=True)
            raise
    finally:
        disc.f.close()


class ImportedDisc:
    """A read-only view of an active installation, with Disc's ISO names."""
    def __init__(self, manifest, allowed):
        manifest = Path(manifest).resolve()
        self.root = root = manifest.parent
        parent = root.parent
        self.manifest = manifest.read_bytes()
        lines = self.manifest.decode('ascii').splitlines()
        header = lines[0].split() if lines else []
        check(len(header) == 7 and header[0] == 'SF3MEDIA1' and lines[-1] == 'END' and
              re.fullmatch('[0-9a-f]{64}', header[-1]), '匯入的媒體映射不完整')
        self.game_id = next((k for k in allowed if tuple(header[1:3]) == TITLES[k][:2]), None)
        check(self.game_id, say('匯入的媒體身份不符', '取り込んだディスクの種類が違います'))
        game_id = self.game_id
        # Windows may change the case of the path. Never use an older generation
        # in preference to a stable directory or its interrupted replacement.
        self.stable = root.name.casefold() == game_id and parent.name.casefold() == 'games'
        self.games = games = parent if self.stable else parent.parent.parent.parent
        check(manifest.name.casefold() == 'media.txt' and (self.stable or (
            parent.name.casefold() == header[2].casefold() and parent.parent.name.casefold() == game_id and
            parent.parent.parent.name.casefold() == 'imported' and games.name.casefold() == 'games' and
            not present(games / game_id) and not present(games / (game_id + '.rollback')) and
            re.fullmatch(r'[0-9a-f]{32}', root.name) and
            re.fullmatch(root.name + r'(?:\r?\n)?', (parent / 'current.txt').read_text(encoding='ascii')))),
            say('需要目前有效的匯入資料', '現在使用中の取り込みデータが必要です'))
        program = root / (game_id + '.sf3')
        check(program.resolve().parent == root and program_digest(program, game_id) == header[-1],
              say('匯入程式與媒體不符', '変換したプログラムとディスクが一致しません'))
        self.data = (root / 'Data').resolve()
        check(self.data.is_relative_to(root), '匯入檔案超出作品目錄')
        self.files, seen = {}, set()
        for line in lines[1:-1]:
            if not line.startswith('D '):
                continue
            fields = line.split(maxsplit=3)
            check(len(fields) == 4 and fields[3].startswith('Data/'), '匯入檔案映射不完整')
            name = fields[3][4:]
            check(not any(part in ('', '.', '..') for part in name[1:].split('/')) and
                  '\\' not in name and ':' not in name and name.upper() not in seen,
                  '匯入檔案名稱不合法')
            seen.add(name.upper())
            self.files[name] = (int(fields[1])-150, int(fields[2]))

    def ident(self):
        return TITLES[self.game_id][:2]

    def read(self, path):
        if path not in self.files:
            raise DiscError(say('缺少匯入檔案：', '取り込みファイルが見つかりません：') + path)
        _, size = self.files[path]
        target = (self.data / path[1:]).resolve()
        check(target.is_relative_to(self.data) and target.stat().st_size == size and size >= 0,
              '匯入檔案不完整')
        data = target.read_bytes()
        check(len(data) == size, '匯入檔案讀取失敗')
        return data


def recompile(gamefile, live, stage, convert):
    """Stage only the new code and its binding. The Launcher owns publication."""
    game_id = configured_title(gamefile)
    live, stage = Path(live).absolute(), Path(stage).absolute()
    check(not reparse(live) and stage.parent == live.parent and
          re.fullmatch(game_id + r'\.stage-[0-9a-f]{32}', stage.name), '重編暫存目錄不符')
    disc = ImportedDisc(live / 'Media.txt', (game_id,))
    check(disc.stable and disc.root == live.resolve(), '請先移轉舊版匯入目錄')
    verify_export(live, game_id)
    stage.mkdir()
    try:
        program = stage / (game_id + '.sf3')
        convert(gamefile, None, str(program), disc=disc)
        check((live / 'Media.txt').read_bytes() == disc.manifest, '重編時匯入資料已變更')
        digest = program_digest(program, game_id).encode('ascii')
        old = disc.manifest.splitlines()[0].split()[-1]
        (stage / 'Media.txt').write_bytes(disc.manifest.replace(old, digest, 1))
        print('STAGED ' + stage.name.split('-')[-1], flush=True)
    except Exception:
        shutil.rmtree(stage, ignore_errors=True)
        raise
