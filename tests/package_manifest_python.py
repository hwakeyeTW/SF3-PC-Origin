"""Fixture-free canonical manifest / ZIP extraction gates (no game or installer)."""
import argparse
import contextlib
import hashlib
import io
import os
from pathlib import Path
import stat
import subprocess
import sys
import tempfile
import warnings
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'converter'))
import package_manifest as pm
import update

COUNT = 0
CORPUS = []


def check(value, label):
    global COUNT
    assert value, label
    COUNT += 1


def rejects(fn, label):
    global COUNT
    try:
        fn()
    except (ValueError, OSError, zipfile.BadZipFile, RuntimeError):
        COUNT += 1
        return
    raise AssertionError('Accepted: ' + label)


def records(payload):
    return {p: (len(b), hashlib.sha256(b).hexdigest()) for p, b in payload.items()}


def archive(path, payload, manifest, extra=()):
    with warnings.catch_warnings():
        warnings.simplefilter('ignore', UserWarning)
        with zipfile.ZipFile(path, 'x', zipfile.ZIP_DEFLATED) as z:
            z.writestr(pm.TOP + pm.NAME, manifest)
            for p, data in payload.items():
                z.writestr(pm.TOP + p, data)
            for name, data in extra:
                z.writestr(name, data)


def unchecked(version, rows):
    return ('\n'.join([pm.MAGIC, 'product=SF3-PC-Origin', 'channel=hwakeye-mod-v',
                        'version=' + version, 'files=' + str(len(rows))] +
                       ['%s\t%d\t%s' % (digest, size, name) for name, (size, digest) in
                        sorted(rows.items(), key=lambda item: item[0].encode('utf-8'))]) + '\n').encode('utf-8')


def parity(native, tmp):
    p = tmp / 'parity.manifest'
    for label, data, expected in CORPUS:
        p.write_bytes(data)
        result = subprocess.run([str(native),str(p)], cwd=tmp, capture_output=True)
        check(result.returncode == (0 if expected else 1), 'Native parity: ' + label + repr(result.returncode))
    print('PASS', len(CORPUS), 'native/Python shared manifest cases')


def main(native=None):
    payload = {p: ('synthetic ' + p).encode() for p in pm.BOOTSTRAP}
    payload.update({f'converter/python/python314.{p}': b'abi' for p in ('dll', 'zip', '_pth')})
    payload.update({'docs/new-empty.txt': b'', 'lang/font12.bin': b'font', 'shaders/screen/test.slang': b'shader',
                    'shader_runtime/extra.dll': b'dll', 'licenses/new.txt': b'notice'})
    payload.update({p: b'synthetic doc' for p in pm.DOCS})
    rows = records(payload)
    raw = pm.canonical('1.0.2', rows)
    CORPUS.extend([('canonical', raw, True), ('version upper', pm.canonical('2147483647.0.0', rows), True)])
    check(pm.parse(raw) == ('1.0.2', rows), 'Canonical parse round-trip')
    check(pm.canonical('1.0.2', dict(reversed(list(rows.items())))) == raw, 'Byte order')
    check(pm.parse(pm.canonical('2147483647.0.0', rows))[0] == '2147483647.0.0', 'Version upper bound')
    # All malformed manifests must fail parse before output creation.
    for label, bad in [
        ('magic', raw.replace(b'MANIFEST_1', b'MANIFEST_2')), ('product', raw.replace(b'product=SF3', b'product=Other')),
        ('channel', raw.replace(b'hwakeye-mod-v', b'fork-v')), ('BOM', b'\xef\xbb\xbf' + raw),
        ('CRLF', raw.replace(b'\n', b'\r\n')), ('no LF', raw[:-1]), ('blank', raw + b'\n'),
        ('bad UTF8', raw[:-1] + b'\xff\n'), ('version leading zero', raw.replace(b'version=1.0.2', b'version=1.00.2')),
        ('version overflow', raw.replace(b'version=1.0.2', b'version=2147483648.0.2')),
        ('count zero prefix', raw.replace(b'files=', b'files=0')), ('count mismatches', raw.replace(b'files=', b'files=1')),
        ('duplicate field', raw.replace(b'channel=', b'product=x\nchannel=')), ('oversize', raw + b'x' * 65536),
        ('noncanonical size', raw.replace(b'\t0\t', b'\t00\t')), ('bad hash', raw.replace(raw.splitlines()[5][:64], b'G'*64, 1)),
        ('uppercase hash', raw.replace(raw.splitlines()[5][:64], raw.splitlines()[5][:64].upper(), 1)),
        ('duplicate row', b'\n'.join(raw.splitlines() + [raw.splitlines()[5]]) + b'\n'),
        ('order', b'\n'.join(raw.splitlines()[:5] + list(reversed(raw.splitlines()[5:]))) + b'\n'),
    ]:
        rejects(lambda: pm.parse(bad), label)
        CORPUS.append((label,bad,False))
    for path in ('games/sc1jp/Data/file', 'games/sc2jp.sf3', 'settings.ini', 'shader-settings.ini',
                 'discs/test.cue', 'saves/quick/state', 'foo.txt', 'package.manifest', 'lang/../x',
                 '/docs/x', 'docs//x', 'docs/x\\y', 'docs/x:ads', 'docs/.hidden', 'docs/x.', 'docs/x ',
                 'docs/X~1.txt', 'docs/COM1.txt', 'docs/CON', 'docs/NuL.txt', 'docs/LPT9', 'docs/PRN.dat',
                 'docs/custom/x', 'docs/MODS/x', 'docs/__pycache__/x', 'docs/x.tmp', 'docs/x.tmp.1',
                 'docs/x.new', 'docs/x.rollback', 'docs/x.stage-1', 'docs/Meta.dat', 'docs/Raw.dat',
                 'docs/Track2.wav', 'docs/secret.pic', 'docs/other.bin', 'docs/settings.ini',
                 'docs/a/b/c/d/e/f/g/h', 'docs/' + 'a' * 240, 'docs/\u4e00.txt', 'Docs/file'):
        test = dict(rows, **{path: (0, '0'*64)})
        rejects(lambda: pm.canonical('1.0.2', test), path)
        CORPUS.append((path,unchecked('1.0.2',test),False))
    for pairs in [('docs/Test.txt', 'docs/test.txt'), ('docs/A/x', 'docs/a/y'), ('docs/f', 'docs/f/g')]:
        test = dict(rows, **dict.fromkeys(pairs, (0, '0'*64)))
        rejects(lambda: pm.canonical('1.0.2', test), str(pairs))
        CORPUS.append((str(pairs),unchecked('1.0.2',test),False))
    for missing in pm.BOOTSTRAP | {'converter/python/python314.zip'}:
        test = {k:v for k,v in rows.items() if k != missing}
        rejects(lambda: pm.canonical('1.0.2', test), missing)
        CORPUS.append((missing,unchecked('1.0.2',test),False))
    rejects(lambda: pm.canonical('1.0.2', dict(rows, **{'converter/python/python315.DLL': (0,'0'*64)})), 'ABI case')
    rejects(lambda: pm.canonical('1.0.2', dict(rows, **{'converter/python/python315.dll': (0,'0'*64)})), 'Second ABI')
    rejects(lambda: pm.canonical('1.0.2', dict(rows, **{'docs/oversize': (pm.MAX_BYTES,'0'*64)})), 'Aggregate bytes')
    rejects(lambda: pm.canonical('1.0.2', dict(rows, **{'docs/test%d'%i:(0,'0'*64) for i in range(128)})), 'Count cap')

    # Test only new throw-away roots. Stage remains absent for structural
    # rejection, or manifest-first recoverable for a streamed digest failure.
    with tempfile.TemporaryDirectory(prefix='sf3-manifest-cp1-') as tmp:
        tmp = Path(tmp)
        if native:
            parity(native, tmp)
        good = tmp / 'good.zip'
        archive(good, payload, raw, ((pm.TOP, b''), (pm.TOP + 'docs/', b'')))
        stage = tmp / 'new'
        with contextlib.redirect_stdout(io.StringIO()) as capture:
            update.main(good, stage)
        check('PROGRESS 100' in capture.getvalue(), 'Extraction progress')
        check(pm.verify_tree(stage, raw) == '1.0.2', 'Exact stage')
        rejects(lambda: update.main(good, stage), 'Existing stage')
        check(pm.verify_tree(stage, raw) == '1.0.2', 'Existing stage unchanged')
        (stage / 'docs' / 'extra').write_bytes(b'x')
        rejects(lambda: pm.verify_tree(stage, raw), 'Extra physical file')
        (stage / 'docs' / 'extra').unlink()
        (stage / 'docs' / 'orphan').mkdir()
        rejects(lambda: pm.verify_tree(stage, raw), 'Extra physical directory')
        (stage / 'docs' / 'orphan').rmdir()
        check(pm.verify_tree(stage, raw) == '1.0.2', 'Restored exact stage')
        symlink = zipfile.ZipInfo(pm.TOP + 'docs/link')
        symlink.create_system = 3
        symlink.external_attr = (stat.S_IFLNK | 0o777) << 16
        reparse = zipfile.ZipInfo(pm.TOP + 'docs/reparse')
        reparse.create_system = 0
        reparse.external_attr = 0x400
        special = zipfile.ZipInfo(pm.TOP + 'docs/fifo')
        special.create_system = 3
        special.external_attr = stat.S_IFIFO << 16
        for label, contents, manifest, extra in [
            ('extra file', payload, raw, ((pm.TOP+'docs/unknown', b'x'),)),
            ('missing payload', {k:v for k,v in payload.items() if k != 'docs/new-empty.txt'}, raw, ()),
            ('wrong size', dict(payload, **{'docs/new-empty.txt': b'x'}), raw, ()),
            ('duplicate', payload, raw, ((pm.TOP+'docs/new-empty.txt', b''),)),
            ('case alias', payload, raw, ((pm.TOP+'DOCS/new-empty.txt', b''),)),
            ('file dir alias', payload, raw, ((pm.TOP+'docs/new-empty.txt/', b''),)),
            ('unknown dir', payload, raw, ((pm.TOP+'other/', b''),)),
            ('traversal', payload, raw, ((pm.TOP+'../outside', b'x'),)),
            ('bad top', payload, raw, (('Other/file', b'x'),)),
            ('symlink', payload, raw, ((symlink,b'x'),)),
            ('reparse', payload, raw, ((reparse,b'x'),)),
            ('special', payload, raw, ((special,b'x'),)),
            ('malformed manifest', payload, raw+b'\n', ()),
        ]:
            zip_path = tmp / (label+'.zip')
            archive(zip_path, contents, manifest, extra)
            absent = tmp / (label+'-stage')
            rejects(lambda: update.main(zip_path, absent), label)
            check(not absent.exists(), 'No stage for ' + label)
        # Malformed local/central flags and actual truncation, independently
        # from the canonical manifest. No staged bytes for these failures.
        data = good.read_bytes()
        c = data.index(b'PK\x01\x02')
        for label, bad in [('truncated archive', data[:-20]),
                           ('encrypted member', data[:c+8]+bytes([data[c+8] | 1])+data[c+9:]),
                           ('unsupported compression', data[:c+10]+b'\x63\x00'+data[c+12:])]:
            zpath = tmp / (label+'.zip')
            zpath.write_bytes(bad)
            absent = tmp / (label+'-stage')
            rejects(lambda: update.main(zpath, absent),label)
            check(not absent.exists(), 'No stage for '+label)
        tamper = tmp / 'tamper.zip'
        changed = dict(payload, **{'shader_runtime/extra.dll':b'DLL'})
        archive(tamper, changed, raw)
        partial = tmp / 'partial'
        with contextlib.redirect_stdout(io.StringIO()):
            rejects(lambda: update.main(tamper, partial), 'Same-size changed digest')
        check((partial / pm.NAME).read_bytes() == raw and not (partial / (pm.NAME+'.new')).exists(),
              'Manifest-first recoverable partial stage')
        rejects(lambda: pm.verify_tree(partial, raw), 'Partial stage not complete')
        # CLI from neutral cwd under isolated Python flags (matches native launch).
        process = subprocess.run([sys.executable,'-I','-B','-X','utf8',str(ROOT/'converter/update.py'),
                                  str(good),str(tmp/'cli')], cwd=tmp, capture_output=True)
        check(process.returncode == 0 and b'PROGRESS 100' in process.stdout, 'Isolated actual CLI')
        check(pm.verify_tree(tmp/'cli',raw) == '1.0.2', 'CLI output exact')
    print('PASS', COUNT, 'Python canonical/ZIP checks; synthetic data only')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--native',type=Path)
    args = parser.parse_args()
    main(args.native.resolve(strict=True) if args.native else None)
