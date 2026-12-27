"""python -X utf8 tests/test_recompile.py. Uses only generated toy media."""
import hashlib, struct, tempfile
from pathlib import Path
from test_media import ROOT, fixture, toy_program, pack_program, setting, media, convert, DiscError
import blood


def reject(fn, *args):
    try:
        fn(*args)
    except (OSError, DiscError):
        return
    raise AssertionError('invalid input accepted')


def recompile(root, title):
    live = root / 'games' / title
    live.mkdir(parents=True)
    program = title + '.sf3'
    (live / program).write_bytes(toy_program(title))
    media.export(fixture(root, True, game_id=title), live)
    config = ROOT / 'games' / (title + '.json')
    stage = live.with_name(title + '.stage-' + 'a'*32)
    before = {p:p.read_bytes() for p in live.rglob('*') if p.is_file()}
    # Change only synthetic native metadata, preserving the real title binding.
    new = pack_program(dict(setting(title), memory={'06000100':'06000200'}), [])

    def compile_local(gamefile, cue, out, disc):
        assert cue is None and disc.ident() == media.TITLES[title][:2]
        assert disc.files['/SUB/INNER.BIN'] == (99, 37)
        assert disc.read('/SUB/INNER.BIN') == bytes([99]) * 37
        Path(out).write_bytes(new)

    reject(media.recompile, config, live, stage, convert)  # not the expected SH-2 CRC
    assert not stage.exists()
    media.recompile(config, live, stage, compile_local)
    assert sorted(p.name for p in stage.iterdir()) == ['Media.txt', program]
    old_sha = hashlib.sha256(before[live / program]).hexdigest().encode()
    new_sha = hashlib.sha256(new).hexdigest().encode()
    assert old_sha != new_sha and (stage / program).read_bytes() == new
    assert (stage / 'Media.txt').read_bytes() == before[live / 'Media.txt'].replace(old_sha, new_sha, 1)
    assert all(p.read_bytes() == data for p, data in before.items())
    reject(media.recompile, config, live, stage, compile_local)  # occupied stage
    reject(media.recompile, config, live, live, compile_local)
    assert all(p.read_bytes() == data for p, data in before.items())


def blood_inputs(root, title):
    # Six header-only figures, each with no animation and no frames.
    data = b''.join(struct.pack('>H14xII', n, 148, 148) for n in blood.FIGURES) + b'\xff\xff' + bytes(66)
    manifest = root / 'games' / title / 'Media.txt'
    names = ['XBTL218.CHR'] if title == 'sc2jp' else blood.SOURCES[setting(title)['product']]
    files = {name:data for name in names}
    files.update({'X8PC%d.BIN' % n:title.encode().ljust(64, b'\0') for n in blood.MODELS})
    entries = []
    for i, (name, payload) in enumerate(files.items()):
        (manifest.parent / 'Data' / name).write_bytes(payload)
        entries.append('D %d %d Data/%s' % (22+i+150, len(payload), name))
    # Only used by the Python Data callback; no second copy of the old extents.
    lines = [s for s in manifest.read_text().splitlines() if not s.startswith('D ')]
    manifest.write_text('\n'.join(lines[:-1] + entries + ['END']) + '\n', encoding='ascii')
    return manifest


def main(root):
    for title in media.TITLES:
        recompile(root, title)
    a, d, p = (blood_inputs(root, t) for t in ('sc2jp', 'sc3jp', 'scpjp'))
    out = root / 'games/sc2jp.blood.stage-test'
    for donor in (p, d):
        blood.local_main(a, donor, out)
        original = out.read_bytes()
        assert original.startswith(b'SF3BLOOD')
        blood.local_main(a, donor, out, True)
        reject(blood.local_main, a, d if donor == p else p, out, True)
        reject(blood.local_main, donor, a, out)
        (donor.parent / 'Data/X8PC872.BIN').unlink()
        reject(blood.local_main, a, donor, out)
        assert out.read_bytes() == original
    print('four local recompiles, CRC rejection, staging, blood donors and failures OK')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as d:
        main(Path(d))
