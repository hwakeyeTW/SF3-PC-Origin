"""Windows x64 developer prompt, from project root:
cl /nologo /std:c++20 /EHsc /O2 /utf-8 /Iruntime/include /FIcompat.h /Fobuild/test_media.obj /Febuild/test_media.exe tests/test_media.cpp
python tests/test_media.py build/test_media.exe [original.cue imported/Media.txt]

The optional pair is read-only. Only the generated toy discs are modified.
"""
import binascii, hashlib, io, json, shutil, struct, subprocess, sys, tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'converter'))
from image import Disc, DiscError
from convert import main as convert, programs
import media
import faces, portraits
from native import pack as pack_program


def setting(game_id):
    game = json.loads((ROOT / 'games' / (game_id + '.json')).read_text(encoding='utf-8'))
    assert (game['product'], game['version'], game['scenario'], game['sum']) == media.TITLES[game_id]
    assert game['title'] == media.expected_title(game_id)
    return game


def toy_program(game_id):
    # The real pack header with a fixed synthetic identity, no SH-2 code.
    return pack_program(setting(game_id), [])


def record(name, lba, size=2048, directory=False):
    n = (34 + len(name)) & ~1
    r = bytearray(n)
    r[0], r[25], r[32] = n, 2 if directory else 0, len(name)
    for i, v in [(2, lba), (10, size)]:
        r[i:i+8] = struct.pack('<I', v) + struct.pack('>I', v)
    r[28:32] = bytes([1, 0, 0, 1])
    r[33:33+len(name)] = name
    return r


def fixture(folder, raw, second=b'ATEST.BIN;1', game_id='sc1jp', audio_lba=250, audio_size=7*2048):
    sectors = [bytearray(2048) for _ in range(100)]
    sectors[0][:16] = b'SEGA SEGASATURN '
    product, version, _, _ = media.TITLES[game_id]
    sectors[0][32:48] = (product.ljust(10) + version).encode('ascii')
    pvd = sectors[16]
    pvd[:7] = b'\1CD001\1'
    volume = 257 if game_id != 'sc1jp' else 100
    pvd[80:88] = struct.pack('<I', volume) + struct.pack('>I', volume)
    pvd[128:132] = bytes([0, 8, 8, 0])
    pvd[156:190] = record(b'\0', 20, directory=True)
    sectors[17][:7] = b'\xffCD001\1'
    for lba in (20, 21):
        entries = record(b'\0', lba, directory=True) + record(b'\1', 20, directory=True)
        if lba == 20:
            entries += record(b'ZTEST.BIN;1', 22, 76 * 2048 - 7)
            entries += record(second, 98, 2048) + record(b'SUB', 21, directory=True)
            if game_id != 'sc1jp':
                # Scale down the data/program lengths; preserve the real
                # three later discs' split BIN + stored INDEX 00/01 gap and alias.
                entries += record(b'CDDA2', audio_lba, audio_size)
        else:
            entries += record(b'INNER.BIN;1', 99, 37)
        sectors[lba][:len(entries)] = entries
    for i in range(22, 100):
        sectors[i][:] = bytes([i]) * 2048
    pcm = [struct.pack('<hh', 1234 + i, -4567 + i) * 588 for i in range(7)]
    data = (b''.join(b'\0' + b'\xff' * 10 + bytes([0, 0, 2, i, 1]) + s + bytes([i + 1]) * 288
                     for i, s in enumerate(sectors)) if raw else b''.join(sectors))
    if game_id != 'sc1jp':
        (folder / 'one.bin').write_bytes(data)
        (folder / 'two.bin').write_bytes(pcm[0] * 150 + b''.join(pcm))
        cue = """FILE "one.bin" BINARY
 TRACK 01 MODE1/%d
 INDEX 01 00:00:00
FILE "two.bin" BINARY
 TRACK 02 AUDIO
 INDEX 00 00:00:00
 INDEX 01 00:02:00
""" % (2352 if raw else 2048)
    elif raw:
        (folder / 'one.bin').write_bytes(data + b''.join(pcm))
        cue = """FILE "one.bin" BINARY
 TRACK 01 MODE1/2352
 INDEX 01 00:00:00
 TRACK 02 AUDIO
 INDEX 00 00:01:25
 INDEX 01 00:01:26
 TRACK 03 AUDIO
 PREGAP 00:00:02
 INDEX 01 00:01:29
"""
    else:
        (folder / 'one.bin').write_bytes(b''.join(sectors))
        (folder / 'two.bin').write_bytes(b''.join(pcm[:4]))
        (folder / 'three.bin').write_bytes(b''.join(pcm[4:]))
        cue = """FILE "one.bin" BINARY
 TRACK 01 MODE1/2048
 INDEX 01 00:00:00
FILE "two.bin" BINARY
 TRACK 02 AUDIO
 INDEX 00 00:00:00
 INDEX 01 00:00:01
FILE "three.bin" BINARY
 TRACK 03 AUDIO
 INDEX 01 00:00:00
"""
    path = folder / 'test.cue'
    path.write_text(cue, encoding='ascii')
    return path


def native_check(sf3, game, progs):
    # Validate native.pack's identity, module order and each SH-2 range CRC
    # against the imported files without executing the supplied native code.
    f = io.BytesIO(sf3.read_bytes())

    def word():
        return struct.unpack('<I', f.read(4))[0]

    assert f.read(8) == b'SF3NAT01'
    assert word() == binascii.crc32(f.getbuffer()[12:])
    head, code = word(), word()
    assert head + code + 20 == len(f.getbuffer())
    assert word() == game['scenario']
    for k in ('product', 'version', 'title', 'id'):
        assert f.read(word()).decode() == game[k]
    f.seek(8 * word(), 1)
    assert word() == len(progs)
    crc = 0
    for name, data, base in progs:
        crc = binascii.crc32(data, crc)
        off, n, length, addr, size, expected, entries, ranges, sig, deep = struct.unpack('<10I', f.read(40))
        assert off + n <= code and addr == base and size == len(data) and f.read(length).decode() == name
        f.seek(8 * entries, 1)
        value = 0
        for _ in range(ranges):
            start, count = word(), word()
            assert start + count <= size
            value = binascii.crc32(data[start:start+count], value)
        assert value == expected, name
        f.seek(8 * (sig + deep), 1)
    assert f.tell() == 20 + head and '%08X' % crc == game['sum']
    print('%d modules, program CRC %08X' % (len(progs), crc))


def compare(exe, cue, manifest, real=False):
    folder = manifest.parent
    disc = Disc(str(cue))
    game_id = media.identify(disc)
    game = setting(game_id)
    sf3 = folder / (game_id + '.sf3')

    class Imported:
        files = disc.files

        def read(self, path):
            return (folder / 'Data' / path[1:]).read_bytes()

    local = Imported()
    try:
        for path in disc.files:
            if path != '/CDDA2':  # directory pointer into PCM, checked sector by sector below
                assert disc.read(path) == local.read(path), path
        if real:
            assert disc.ident() == (game['product'], game['version'])
            progs = programs(game, local)
            assert progs == programs(game, disc)
            native_check(sf3, game, progs)
    finally:
        disc.f.close()
    subprocess.run([exe, cue, manifest, sf3, str(game['scenario'])], check=True)


def failed_imports(cue, folder, game_id):
    game = ROOT / 'games' / (game_id + '.json')
    root = folder / 'installed'
    root.mkdir()
    marker = root / 'current.txt'
    marker.write_bytes(b'old\n')
    source = folder / 'one.bin'
    original = source.read_bytes()

    def interrupted(gamefile, cue, out, disc):
        Path(out).write_bytes(b'partial')
        raise OSError('interrupted')

    for data, callback in [(original, interrupted), (original, convert),
                           (original.replace(media.TITLES[game_id][1].encode('ascii'), b'V0.000'), convert), (original[:-1], convert)]:
        source.write_bytes(data)
        try:
            media.install(game, cue, '--media', root, callback, replace=True)
        except (DiscError, OSError) as e:
            if callback == convert:
                assert isinstance(e, DiscError)
            else:
                assert str(e) == 'interrupted'
        else:
            raise AssertionError('incomplete import published')
        assert source.read_bytes() == data
        assert marker.read_bytes() == b'old\n' and list(root.iterdir()) == [marker]
    source.write_bytes(original)
    # Missing audio is not a complete original. No stage is created.
    old_cue = cue.read_text(encoding='ascii')
    cue.write_text(old_cue.split(' TRACK 02')[0].split('FILE "two.bin"')[0], encoding='ascii')
    try:
        media.install(game, cue, '--media', root, convert, replace=True)
    except DiscError:
        assert marker.read_bytes() == b'old\n' and list(root.iterdir()) == [marker]
    else:
        raise AssertionError('missing audio published')
    finally:
        cue.write_text(old_cue, encoding='ascii')
    # Wrong title must fail before staging, even if the converter callback
    # would otherwise pretend to succeed.
    other = 'sc2jp' if game_id == 'sc1jp' else 'sc1jp'
    try:
        media.install(ROOT / 'games' / (other + '.json'), cue, '--stage', root, interrupted)
    except DiscError:
        assert marker.read_bytes() == b'old\n' and list(root.iterdir()) == [marker]
    else:
        raise AssertionError('wrong title published')


def generations(exe, folder, source, game_id):
    base = folder / 'launcher'
    prefix = base.as_posix() + '/'
    _, version, scenario, _ = media.TITLES[game_id]
    legacy = base / 'games/imported' / game_id / version
    marker = legacy / 'current.txt'
    root = base / 'games' / game_id
    back = root.with_name(root.name + '.rollback')
    old, new = 'a' * 32, 'b' * 32
    stage = root.with_name(root.name + '.stage-' + new)
    for other in [legacy.parent / 'V0.000', legacy.parents[1] / 'unsupported/V1.001']:
        shutil.copytree(source, other / old)
        (other / 'current.txt').write_text(old + '\n')
    def current(expected=''):
        subprocess.run([exe, '--current', prefix, expected, str(scenario-1)], check=True)
    def command(name, value='', rc=0, replace=False):
        argv = [exe, name, prefix, value, str(scenario-1)]
        if replace: argv.append('replace')
        assert subprocess.run(argv).returncode == rc

    current()
    shutil.copytree(source, legacy / old)
    shutil.copytree(source, legacy / new)
    current()
    marker.write_text(old + '\n')
    old_pointer = marker.read_bytes()
    current((legacy / old).as_posix() + '/')
    for bad in ('../', old + '\n' + new, 'c' * 32, ''):
        marker.write_text(bad + '\n')
        current()
    marker.write_bytes(old_pointer)
    # A legacy root being read cannot be migrated until the game exits.
    command('--migrate-held')
    assert (legacy/old).is_dir() and not root.exists()
    command('--migrate')
    assert not (legacy/old).exists() and (legacy/new).is_dir() and marker.read_bytes()==old_pointer
    current(root.as_posix() + '/')
    command('--migrate', rc=2)       # must never replace an existing stable root
    # Stable corruption does not silently fall back to a valid old generation.
    marker.write_text(new + '\n')
    f = root/'Data/ZTEST.BIN'; data=f.read_bytes(); f.unlink()
    current()
    f.write_bytes(data)
    current(root.as_posix() + '/')
    marker.write_bytes(old_pointer)
    shutil.copytree(source, stage)
    for name in ['Data/ZTEST.BIN', 'Track2.wav', 'Meta.dat', 'Media.txt', game_id + '.sf3']:
        file = stage / name
        data = file.read_bytes()
        if name.endswith('.sf3'):
            file.write_bytes(b'X' + data[1:])
        else:
            file.unlink()
        command('--publish', new, rc=2, replace=True)
        assert marker.read_bytes() == old_pointer and not back.exists()
        current(root.as_posix() + '/')
        file.write_bytes(data)
    command('--publish', new, rc=2)  # unconfirmed replacement fails
    command('--publish-held', new)   # open no-delete-share directory handle
    command('--rollback-test', new)  # deterministic second rename failure, restoration
    assert stage.is_dir() and not back.exists()
    current(root.as_posix() + '/')
    # Existing rollback is never deleted or used instead of valid live.
    shutil.copytree(source, back)
    sentinel = back/'keep.txt'; sentinel.write_text('prior backup')
    command('--publish', new, rc=2, replace=True)
    assert sentinel.read_text() == 'prior backup'
    shutil.rmtree(back)               # only this synthetic test's backup
    command('--publish', new, replace=True)
    assert not back.exists() and not stage.exists() and marker.read_bytes()==old_pointer
    current(root.as_posix() + '/')
    stage.mkdir()
    for file in (root / 'Media.txt', *root.glob('*.sf3')):
        shutil.copy2(file, stage)
    command('--pair-test', new)
    assert not stage.exists()
    current(root.as_posix() + '/')
    # A process interrupted between renames can be recovered, only from its
    # fixed verified rollback, never arbitrarily from legacy or stage.
    root.rename(back)
    current()
    f=back/'Data/ZTEST.BIN'; data=f.read_bytes(); f.unlink()
    command('--recover', rc=2)
    current()
    f.write_bytes(data)
    command('--recover')
    current(root.as_posix() + '/')
    assert not back.exists()
    # A damaged/unrecognized old directory is retained even after a
    # successful explicit replacement; no unknown data is discarded.
    f=root/'Data/ZTEST.BIN'; f.write_bytes(b'bad old root')
    sentinel=root/'keep.txt';sentinel.write_text('unrecognized old data')
    newest='d'*32;fresh=root.with_name(root.name+'.stage-'+newest)
    shutil.copytree(source,fresh)
    command('--publish',newest,replace=True)
    current(root.as_posix()+'/')
    assert (back/'keep.txt').read_text()=='unrecognized old data' and not fresh.exists()


def synthetic(exe, folder, raw, game_id):
    cue = fixture(folder, raw, game_id=game_id)
    out = folder / 'imported files'
    out.mkdir()
    sf3 = out / (game_id + '.sf3')
    sf3.write_bytes(toy_program(game_id))
    media.export(cue, out)
    manifest = out / 'Media.txt'
    compare(exe, cue, manifest)
    if game_id == 'sc2jp':
        subprocess.run([exe, '--controller', cue, manifest], check=True)
    # A local recompile stages only the new pair. The live folder supplies
    # every payload and the map may differ only in the sibling program SHA.
    stage = folder / 'pair'
    stage.mkdir()
    staged = stage / 'Media.txt'
    shutil.copy2(sf3, stage / sf3.name)
    shutil.copy2(manifest, staged)
    command = [exe, '--recompile', out, stage, str(setting(game_id)['scenario'])]
    subprocess.run(command, check=True)
    staged.write_bytes(manifest.read_bytes().replace(b'T 1 ', b'T 01 ', 1))
    assert subprocess.run(command).returncode == 2
    shutil.copy2(manifest, staged)
    (stage / sf3.name).write_bytes(b'invalid')
    assert subprocess.run(command).returncode == 2
    generations(exe, folder, out, game_id)
    for path in (sf3, out / 'Data/ZTEST.BIN', next(out.glob('*.wav'))):
        old = path.read_bytes()
        path.write_bytes(b'X' + old[1:] if path == sf3 else b'')
        subprocess.run([exe, '--reject', manifest, sf3], check=True)
        path.write_bytes(old)
    # A recalculated SHA is not enough if the actual program identity differs.
    other = 'sc2jp' if game_id == 'sc1jp' else 'sc1jp'
    manifest_bytes = manifest.read_bytes()
    old_program = sf3.read_bytes()
    for field in ('scenario', 'id', 'product', 'version', 'title'):
        wrong_game = setting(game_id)
        wrong_game[field] = setting(other)[field]
        wrong_program = pack_program(wrong_game, [])
        sf3.write_bytes(wrong_program)
        manifest.write_bytes(manifest_bytes.replace(hashlib.sha256(old_program).hexdigest().encode(),
                                                    hashlib.sha256(wrong_program).hexdigest().encode(), 1))
        subprocess.run([exe, '--reject', manifest, sf3], check=True)
    sf3.write_bytes(old_program)
    manifest.write_bytes(manifest_bytes)
    # The original IP also has to agree with the manifest and program.
    meta = out / 'Meta.dat'
    original = meta.read_bytes()
    assert original[32:39] == media.TITLES[game_id][0].encode()
    meta.write_bytes(original[:32] + media.TITLES[other][0].encode() + original[39:])
    subprocess.run([exe, '--reject', manifest, sf3], check=True)
    meta.write_bytes(original)
    if game_id != 'sc1jp':
        assert not (out / 'Data/CDDA2').exists()
    failed_imports(cue, folder, game_id)
    for i, name in enumerate([b'ztest.bin;1', b'CON.BIN;1', b'../X;1']):
        bad = folder / str(i)
        bad.mkdir()
        (bad / (game_id + '.sf3')).write_bytes(toy_program(game_id))
        try:
            media.export(fixture(folder, raw, name, game_id), bad)
        except DiscError:
            assert not (bad / 'Media.txt').exists()
        else:
            raise AssertionError(name)
    if game_id != 'sc1jp':
        # The only verified audio alias must start at INDEX 01 and fit the
        # program audio span. Out-of-data references are otherwise refused.
        for i, (lba, size) in enumerate(((249, 7*2048), (250, 8*2048))):
            bad = folder / ('bad-audio-ref-' + str(i))
            bad.mkdir()
            (bad / (game_id + '.sf3')).write_bytes(toy_program(game_id))
            try:
                media.export(fixture(folder, raw, game_id=game_id, audio_lba=lba, audio_size=size), bad)
            except DiscError:
                assert not (bad / 'Media.txt').exists()
            else:
                raise AssertionError('invalid CDDA2 alias admitted')
    return out


def joint_active(exe, folder, sources):
    base = folder.as_posix() + '/'
    generation = 'a' * 32
    dirs = {}
    for game_id in media.TITLES:
        _, _, scenario, _ = media.TITLES[game_id]
        dest = folder / 'games' / game_id
        stage = dest.with_name(dest.name + '.stage-' + generation)
        shutil.copytree(sources[game_id], stage)
        dirs[game_id] = dest
        subprocess.run([exe, '--publish', base, generation, str(scenario-1)], check=True)
    for game_id, dest in dirs.items():
        _, _, scenario, _ = media.TITLES[game_id]
        subprocess.run([exe, '--current', base, dest.as_posix() + '/', str(scenario-1)], check=True)
        other = tuple(media.TITLES)[scenario % len(media.TITLES)]
        other_selected = media.TITLES[other][2] - 1
        subprocess.run([exe, '--reject', dest / 'Media.txt', dirs[other] / (other + '.sf3')], check=True)
        cross = dirs[other].with_name(other + '.stage-' + 'b' * 32)
        shutil.copytree(dest, cross)
        assert subprocess.run([exe, '--publish', base, 'b' * 32, str(other_selected), 'replace']).returncode == 2
        subprocess.run([exe, '--current', base, dirs[other].as_posix() + '/', str(other_selected)], check=True)
    subprocess.run([exe, '--current', base, '', '4'], check=True)
    # Same title, other title, user cancellation, target invalidated during
    # confirmation and incomplete/unimported target. No settings or roots changed.
    def choose(selected, running, confirm, expected):
        subprocess.run([exe,'--choose',base,str(selected),str(running),confirm,str(expected)],check=True)
    choose(0,1,'skip',0)          # same/no-op, no confirmation
    choose(1,1,'no',2)            # cancel
    choose(2,1,'yes',3)           # validated target, exact new launch args
    choose(3,1,'invalidate',1)    # re-resolve after confirmation
    missing=dirs['scpjp']/'Data/ZTEST.BIN'; data=missing.read_bytes();missing.unlink()
    choose(3,1,'skip',1)
    missing.write_bytes(data)
    choose(4,1,'skip',1)          # unsupported/unimported
    for game_id,dest in dirs.items():
        subprocess.run([exe,'--current',base,dest.as_posix()+'/',str(media.TITLES[game_id][2]-1)],check=True)



def direct_installs(exe, folder):
    # Only fresh synthetic discs, metadata-only programs and isolated roots.
    cues = {}
    for game_id in media.TITLES:
        src = folder / game_id
        src.mkdir()
        cues[game_id] = fixture(src, True, game_id=game_id)

    def config(game_id):
        return ROOT / 'games' / (game_id + '.json')

    def toy_convert(gamefile, cue, out, disc):
        game_id = json.loads(Path(gamefile).read_text(encoding='utf8'))['id']
        assert media.identify(disc) == game_id
        Path(out).write_bytes(toy_program(game_id))

    def must_not_convert(*args, **kwargs):
        raise AssertionError('invalid settings or root reached conversion')

    def snapshot(root):
        return sorted((p.relative_to(root).as_posix(),
                       hashlib.sha256(p.read_bytes()).hexdigest() if p.is_file() else None)
                      for p in root.rglob('*'))

    def rejected(gamefile, cue, root, mode='--media'):
        before = snapshot(root)
        existed = root.exists()
        try:
            media.install(gamefile, cue, mode, root, must_not_convert)
        except DiscError:
            assert root.exists() == existed and snapshot(root) == before
        else:
            raise AssertionError('invalid direct publication accepted')

    base = folder / 'launcher'
    roots = {game_id: base / 'games' / game_id for game_id in cues}
    for scenario, game_id in enumerate(cues, 1):
        root = roots[game_id]
        media.install(config(game_id), cues[game_id], '--media', root, toy_convert)
        assert not (root / 'current.txt').exists()
        subprocess.run([exe, '--current', base.as_posix() + '/', root.as_posix() + '/', str(scenario-1)],
                       check=True)

    # A valid second-disc source must not write into the formal first-disc
    # root. Also refuse a wrong version directory before creating it.
    rejected(config('sc2jp'), cues['sc2jp'], roots['sc1jp'])
    rejected(config('sc2jp'), cues['sc2jp'], roots['sc1jp'], '--stage')
    rejected(config('sc1jp'), cues['sc1jp'], roots['sc2jp'])
    rejected(config('sc2jp'), cues['sc2jp'], base/'games/imported/sc2jp/V1.005')
    rejected(config('sc2jp'), cues['sc2jp'], base/'games/imported/sc2jp/V1.003'/('a'*32))
    rejected(config('sc2jp'), cues['sc2jp'], base/'games/sc1jp/Data')
    # Explicit CLI replacement required, even with a valid source.
    rejected(config('sc2jp'), cues['sc2jp'], roots['sc2jp'])
    media.install(config('sc2jp'), cues['sc2jp'], '--media', roots['sc2jp'], toy_convert, replace=True)
    assert not roots['sc2jp'].with_name('sc2jp.rollback').exists()
    # Actual Python --stage and C++ publish agree on sibling naming.
    newbase=folder/'stage-launcher'
    for game_id in cues:
        root=newbase/'games'/game_id
        media.install(config(game_id),cues[game_id],'--stage',root,toy_convert)
        stages=list(root.parent.glob(game_id+'.stage-*'))
        assert len(stages)==1 and not root.exists()
        ident=stages[0].name.rsplit('-',1)[1]
        subprocess.run([exe,'--publish',newbase.as_posix()+'/',ident,str(media.TITLES[game_id][2]-1)],check=True)
        assert root.is_dir() and not stages[0].exists()
    rejected(config('scpjp'), cues['scpjp'], roots['sc3jp'])
    rejected(config('sc3jp'), cues['sc3jp'], roots['scpjp'], '--stage')

    # A title-only setting mismatch is refused before conversion or publish.
    bad_config = folder / 'wrong-title.json'
    game = setting('sc2jp')
    game['title'] = setting('sc1jp')['title']
    bad_config.write_text(json.dumps(game, ensure_ascii=False), encoding='utf8')
    rejected(bad_config, cues['sc2jp'], roots['sc2jp'])
    game = setting('scpjp')
    game['title'] = 'Shining Force III Scenario 4 (Japan) 6106979 V1.000'
    bad_config.write_text(json.dumps(game, ensure_ascii=False), encoding='utf8')
    rejected(bad_config, cues['scpjp'], roots['scpjp'])

    # Custom roots remain usable, including a valid second-disc import; a
    # different title may not replace a clearly identified active generation.
    custom = folder / 'custom import root'
    media.install(config('sc2jp'), cues['sc2jp'], '--media', custom, toy_convert)
    compare(exe, cues['sc2jp'], custom / 'Media.txt')
    back = custom.with_name(custom.name + '.rollback')
    back.mkdir(); (back/'keep.txt').write_text('keep')
    rejected(config('sc2jp'), cues['sc2jp'], custom)
    assert (back/'keep.txt').read_text() == 'keep'
    rejected(config('sc1jp'), cues['sc1jp'], custom)
    damaged=folder/'damaged custom'
    damaged.mkdir();(damaged/'keep.txt').write_text('unknown old content')
    media.install(config('sc2jp'),cues['sc2jp'],'--media',damaged,toy_convert,replace=True)
    assert (damaged.with_name(damaged.name+'.rollback')/'keep.txt').read_text()=='unknown old content'
    compare(exe,cues['sc2jp'],damaged/'Media.txt')
    # A valid manifest SHA cannot replace the native body CRC.
    corrupt=folder/'crc reject'
    def wrong_crc(gamefile,cue,out,disc):
        toy_convert(gamefile,cue,out,disc)
        p=Path(out);data=bytearray(p.read_bytes());data[8]^=1;p.write_bytes(data)
    try:
        media.install(config('sc2jp'),cues['sc2jp'],'--media',corrupt,wrong_crc)
    except DiscError:
        assert not corrupt.exists() and not list(folder.glob('crc reject.stage-*'))
    else:
        raise AssertionError('bad native body CRC published')
    print('direct publication: formal, custom, wrong root/version/title, active preservation OK')


def face_pairs(exe, folder):
    # Same real manifest/Data/portraits callback path, tiny invented payloads.
    # None of these bytes are game assets; the KAO-style whole-file op is enough
    # to exercise the unchanged portrait algorithm and exact .faces format.
    cues = {}
    contents = {}
    for game_id in ('sc3jp', 'scpjp'):
        toy = folder / game_id
        toy.mkdir()
        cues[game_id] = fixture(toy, False, game_id=game_id)
        if game_id == 'scpjp':
            data = toy / 'one.bin'
            b = bytearray(data.read_bytes())
            b[22*2048] ^= 0x55
            data.write_bytes(b)
        d = Disc(cues[game_id])
        try:
            contents[game_id] = {path: d.read(path) for path in ('/ZTEST.BIN', '/ATEST.BIN')}
        finally:
            d.f.close()
    old, new = contents['sc3jp']['/ZTEST.BIN'], contents['scpjp']['/ZTEST.BIN']
    op = {'src_sha1': {p: portraits.sha1(b) for p,b in contents['scpjp'].items()},
          'dst_sha1': {'/ZTEST.BIN': portraits.sha1(old)},
          'out_sha1': {'/ZTEST.BIN': portraits.sha1(new)},
          'face32_src': '/ATEST.BIN', 'face32': {}, 'face64': {}}
    expected = faces.build_faces(op, contents['sc3jp'].__getitem__, contents['scpjp'].__getitem__)
    assert expected
    def rejected(a, b, output, verify=False):
        was = output.read_bytes() if output.exists() else None
        try:
            faces.local_main(a, b, output, verify=verify, op=op)
        except (DiscError, portraits.PortraitError, OSError, ValueError):
            assert (output.read_bytes() if output.exists() else None) == was
        else:
            raise AssertionError('bad portrait inputs admitted')
    for order in (('sc3jp','scpjp'), ('scpjp','sc3jp')):
        base = folder / ('first-' + order[0])
        base_s = base.as_posix() + '/'
        generation = 'a' * 32
        use_legacy = order[0] == 'scpjp'
        mixed_case = sys.platform == 'win32' and use_legacy
        live = {k:base/'games'/k for k in cues}
        legacy = {}
        for game_id in ('sc3jp','scpjp'):
            _, version, scenario, _ = media.TITLES[game_id]
            if use_legacy:
                root = base/'games/imported'/game_id/version
                if mixed_case:
                    root = base/'GaMeS/ImPoRtEd'/game_id.upper()/version.lower()
                legacy[game_id] = root
                path = root/generation
            else:
                path = live[game_id].with_name(game_id+'.stage-'+generation)
            path.mkdir(parents=True)
            (path / (game_id+'.sf3')).write_bytes(toy_program(game_id))
            media.export(cues[game_id], path)
            if mixed_case:
                # Actual different directory entry casing on Windows.
                temp = path/'manifest-case-test.tmp'
                (path/'Media.txt').rename(temp)
                temp.rename(path/'mEdIa.TxT')
                assert (path/'Media.txt').resolve().name == 'mEdIa.TxT'
        def publish(game_id, ident, replace=False):
            selected = media.TITLES[game_id][2]-1
            argv = [exe,'--publish',base_s,ident,str(selected)]
            if replace: argv.append('replace')
            subprocess.run(argv,check=True)
            subprocess.run([exe,'--current',base_s,live[game_id].as_posix()+'/',str(selected)],check=True)
        def activate(game_id):
            if use_legacy:
                selected = media.TITLES[game_id][2]-1
                version = media.TITLES[game_id][1]
                (legacy[game_id]/'current.txt').write_text(generation+'\n')
                canonical = base/'games/imported'/game_id/version/generation
                subprocess.run([exe,'--current',base_s,canonical.as_posix()+'/',str(selected)],check=True)
            else:
                publish(game_id,generation)
        a,b=((legacy[k]/generation if use_legacy else live[k])/'Media.txt' for k in ('sc3jp','scpjp'))
        output=base/'games/sc3jp.faces'
        activate(order[0])
        rejected(a,b,output)    # one title independently playable
        activate(order[1])
        faces.local_main(a,b,output,op=op)
        assert output.read_bytes()==expected
        original_mtime = output.stat().st_mtime_ns
        build = portraits.build
        def unexpected_build(*args):
            raise AssertionError('read-only readiness recompressed portraits')
        portraits.build = unexpected_build
        try:
            faces.local_main(a,b,output,verify=True,op=op)
        finally:
            portraits.build = build
        assert output.read_bytes()==expected and output.stat().st_mtime_ns==original_mtime
        if use_legacy:
            # Both orders remain supported: legacy pair, mixed stable/legacy,
            # then the two stable roots with no new portrait bytes.
            old_a=a
            subprocess.run([exe,'--migrate',base_s,'','2'],check=True)
            a=live['sc3jp']/'Media.txt'
            faces.local_main(a,b,output,verify=True,op=op)
            # Even if the old marker points to an intact retained generation,
            # it is no longer current when the stable root exists.
            shutil.copytree(live['sc3jp'],old_a.parent)
            rejected(old_a,b,output,verify=True)
            subprocess.run([exe,'--migrate',base_s,'','3'],check=True)
            b=live['scpjp']/'Media.txt'
            if mixed_case:
                # Case-insensitive known stable title and media path.
                temp = live['sc3jp'].with_name('case-temp')
                live['sc3jp'].rename(temp)
                temp.rename(live['sc3jp'].with_name('SC3JP'))
            faces.local_main(a,b,output,verify=True,op=op)
            assert output.stat().st_mtime_ns==original_mtime
        output.write_bytes(expected[:-1]+bytes([expected[-1]^1]))
        rejected(a,b,output,verify=True)
        output.write_bytes(expected)
        before=output.stat().st_mtime_ns
        # Same content, republish from a sibling stage; path is stable and
        # valid old optional output must be reused without rewriting.
        next_id='b'*32
        next_dir=live['sc3jp'].with_name('sc3jp.stage-'+next_id)
        shutil.copytree(live['sc3jp'],next_dir)
        publish('sc3jp',next_id,replace=True)
        faces.local_main(a,b,output,op=op)
        assert output.read_bytes()==expected and output.stat().st_mtime_ns==before
        rejected(b,a,output)
        wrong_name = a.with_name('Other.txt')
        shutil.copyfile(a, wrong_name)
        rejected(wrong_name,b,output)
        rejected(wrong_name,b,output,verify=True)
        file=live['scpjp']/'Data/ZTEST.BIN'; data=file.read_bytes()
        file.write_bytes(b'X'+data[1:])
        rejected(a,b,output);rejected(a,b,output,verify=True)
        file.write_bytes(data)
        file.unlink()
        rejected(a,b,output);rejected(a,b,output,verify=True)
        file.write_bytes(data)
        manifest=a.read_bytes()
        a.write_bytes(manifest.replace(b'Data/ZTEST.BIN',b'Data/../ZTEST.BIN',1))
        rejected(a,b,output)
        a.write_bytes(manifest)
        faces.local_main(a,b,output,verify=True,op=op)
        # Stable path names can remain identical while the input changes.
        # The staged portrait result must be checked again before publication.
        staged=output.with_name('sc3jp.faces.stage-cancel-test')
        faces.local_main(a,b,staged,op=op)
        assert staged.read_bytes()==expected and output.read_bytes()==expected
        file.write_bytes(b'X'+data[1:])
        rejected(a,b,staged,verify=True)
        file.write_bytes(data)
        faces.local_main(a,b,staged,verify=True,op=op)
        assert output.read_bytes()==expected and output.stat().st_mtime_ns==before
    print('portrait callback/legacy bytes, both import orders, reimport, wrong/missing/path escape, staged preservation OK')


def package_guard(folder):
    import runpy
    namespace=runpy.run_path(str(ROOT/'tools/package.py'))
    package=namespace['main']
    protected=['games/imported/keep','saves/keep','settings.ini','games/sc1jp.sf3',
               'games/sc3jp.faces','games/sc3jp.faces.new','games/sc3jp.faces.stage-test']
    for game_id in media.TITLES:
        protected += ['games/'+game_id+'/keep',
                      'games/'+game_id+'.stage-test/keep',
                      'games/'+game_id+'.rollback/keep']
    if sys.platform == 'win32':
        protected += ['GaMeS/SC3JP/keep','GaMeS/SCPJP.ROLLBACK/keep']
    for i,rel in enumerate(protected):
        out=folder/str(i);sentinel=out/rel
        sentinel.parent.mkdir(parents=True)
        sentinel.write_bytes(b'preserve the player data')
        package.__globals__['OUT']=out.as_posix()+'/'
        try:
            package()
        except SystemExit as e:
            assert 'move it away first' in str(e)
            assert sentinel.read_bytes()==b'preserve the player data'
        else:
            raise AssertionError('package guard allowed an existing player root')
    print('package guard: all four stable roots, stages, backups, old root and saves protected')


if __name__ == '__main__':
    if len(sys.argv) == 3 and sys.argv[2] == '--direct-installs' and __debug__:
        with tempfile.TemporaryDirectory() as d:
            direct_installs(sys.argv[1], Path(d))
        sys.exit(0)
    if len(sys.argv) not in (2, 4) or not __debug__:
        sys.exit(__doc__)
    with tempfile.TemporaryDirectory() as d:
        root = Path(d)
        sources = {}
        for game_id in media.TITLES:
            for raw in (True, False):
                folder = root / (game_id + ('-raw' if raw else '-cooked'))
                folder.mkdir()
                sources[game_id] = synthetic(sys.argv[1], folder, raw, game_id)
        joint_active(sys.argv[1], root / 'joint', sources)
        direct = root / 'direct'
        direct.mkdir()
        direct_installs(sys.argv[1], direct)
        portrait = root / 'portraits'
        portrait.mkdir()
        face_pairs(sys.argv[1], portrait)
        package_guard(root/'package-guard')
    if len(sys.argv) == 4:
        compare(sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3]), real=True)
