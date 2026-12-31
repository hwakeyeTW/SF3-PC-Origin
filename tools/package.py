"""Makes dist/SF3-PC-Origin/: python -B -X utf8 tools/package.py --librashader-dll PATH --zip
The program, the converter with its own copy of this computer's Python (PSF licence, which lets it be passed on), the
translation. Nothing of the game: every player's own discs are converted on the player's computer."""
import argparse, glob, hashlib, json, os, py_compile, re, shutil, sys, zipfile
sys.dont_write_bytecode = True
from pathlib import Path
R = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); os.chdir(R)
OUT = 'dist/SF3-PC-Origin/'
sys.path.insert(0, os.path.join(R, 'converter'))
from package_manifest import (NAME, TOP, DOCS, GAMES, canonical, check_stat, file_record, inventory, require, verify_tree)
from update import validated_archive

CONVERTER = ('convert', 'analyze', 'emit', 'native', 'isa', 'image', 'media', 'faces', 'blood', 'portraits', 'update', 'say', 'package_manifest')
LEFT_OUT = {'test', 'idlelib', 'tkinter', 'ensurepip', 'lib2to3', 'turtledemo', 'site-packages', '__pycache__', 'venv', 'pydoc_data', 'curses', 'sqlite3', 'dbm', 'distutils', 'unittest', 'wsgiref', 'xmlrpc', '_pyrepl', 'msilib'}
PYD = ('_socket', 'select', '_multiprocessing', '_queue', '_overlapped', '_asyncio', '_ctypes', 'unicodedata')


def copy(a, b):
    os.makedirs(os.path.dirname(b), exist_ok=True); shutil.copy2(a, b)


def python(to):
    base, v = sys.base_prefix, '%d%d' % sys.version_info[:2]
    for f in ('python.exe', 'python%s.dll' % v, 'python3.dll', 'vcruntime140.dll', 'vcruntime140_1.dll'):
        if os.path.exists(os.path.join(base, f)): copy(os.path.join(base, f), to + f)
    copy(os.path.join(base, 'LICENSE.txt'), to + 'LICENSE.txt')
    for f in PYD:
        if os.path.exists('%s/DLLs/%s.pyd' % (base, f)): copy('%s/DLLs/%s.pyd' % (base, f), to + f + '.pyd')
    for f in glob.glob(base + '/DLLs/libffi*.dll'): copy(f, to + os.path.basename(f))
    lib = os.path.join(base, 'Lib')
    with zipfile.ZipFile(to + 'python%s.zip' % v, 'w', zipfile.ZIP_DEFLATED) as z:
        for d, ds, fs in os.walk(lib):
            ds[:] = [x for x in ds if x not in LEFT_OUT]
            for f in fs:
                if not f.endswith('.py') or f in ('turtle.py', 'pydoc.py', 'doctest.py'): continue
                n = os.path.relpath(os.path.join(d, f), lib)
                c = py_compile.compile(os.path.join(d, f), 'build/x.pyc', n, doraise=True, invalidation_mode=py_compile.PycInvalidationMode.UNCHECKED_HASH)
                z.write(c, n + 'c')
    open(to + 'python%s._pth' % v, 'w').write('python%s.zip\n.\n' % v)


def release_basename(exe):
    """Read the updater's naming contract and reject a stale build before touching dist."""
    with open('runtime/include/version.h', encoding='utf-8') as f:
        header = f.read()

    def literal(name, pattern):
        defs = re.findall(r'^#define[ \t]+' + name + r'[ \t]+(.+)$', header, re.MULTILINE)
        match = re.fullmatch(r'"(' + pattern + r')"', defs[0].strip()) if len(defs) == 1 else None
        if not match: sys.exit('Invalid release definition: ' + name)
        return match[1]

    part = r'(?:0|[1-9][0-9]{0,9})'
    version = literal('SF3_VERSION', part + r'(?:\.' + part + r'){2}')
    if any(int(n) > 2147483647 for n in version.split('.')): sys.exit('Invalid SF3_VERSION')
    tag = literal('SF3_TAG_PREFIX', r'[a-z0-9][a-z0-9-]{0,60}-v') + version
    prefix = literal('SF3_ASSET_PREFIX', r'[A-Za-z0-9][A-Za-z0-9-]{0,60}-')
    with open(exe, 'rb') as f:
        program = f.read()
    if tag.encode('ascii') + b'\0' not in program or prefix.encode('ascii') not in program:
        sys.exit('Build first: native.exe does not match the release channel/version ' + tag)
    if prefix != 'SF3-PC-Origin-' or tag != 'hwakeye-mod-v' + version:
        sys.exit('Invalid managed package identity')
    return prefix + tag, version


def shader_files(dll):
    require(file_record(dll) == (7806464, '2989939b157683b1e578ead3753bb59ddc11b626a59be1b0176b888effea715d'),
            'Unexpected librashader DLL identity')
    root = Path('shaders/screen/crt-lottes')
    preset = {
        'crt/crt-lottes.slangp': (94, '51bdf93aa6e3dd8605bf1c2b19af1f511672b53f3551d8de1041e02a7bbf9610'),
        'crt/shaders/crt-lottes.slang': (9540, 'e382eec413c2acf5d03cce65d447347553032acf2e550826d0142a9c51d559ef'),
    }
    for path, record in preset.items():
        require(file_record(root / path) == record, 'Unexpected curated shader identity: ' + path)
    metadata = json.loads((root / 'manifest.json').read_text(encoding='utf-8'))
    require(metadata['commit'] == '16d0b66f03744185bdeb674e068f7702047942e6' and
            {x['path']: (x['bytes'], x['sha256']) for x in metadata['files']} == preset,
            'Unexpected curated shader provenance')
    paths = {str(root / path): root.as_posix() + '/' + path for path in
             (*preset, 'manifest.json', 'CRT-LOTTES-NOTICE.txt')}
    paths[str(dll)] = 'shader_runtime/librashader.dll'
    paths['third_party/librashader/LICENSE-MPL-2.0.md'] = 'shader_runtime/LICENSE-MPL-2.0.md'
    paths['third_party/librashader/SOURCE.txt'] = 'shader_runtime/SOURCE.txt'
    for name in ('C-HEADER-MIT.txt', 'BUILD-INVENTORY.json', 'THIRD-PARTY-NOTICES.txt', 'RUST-COPYRIGHT-LIBRARY.html'):
        paths['third_party/librashader/' + name] = 'shader_runtime/' + name
    return paths


def main():
    root = Path(OUT)
    # Refuse any non-empty existing output before build/argument validation.
    if root.exists() or root.is_symlink():
        check_stat(root, True)
        if list(root.iterdir()):
            sys.exit('Package directory is not empty; move it away first before rebuilding.')
    parser = argparse.ArgumentParser(description='Build manifest-managed SF3 package (distribution requires separate review)')
    parser.add_argument('--zip', action='store_true')
    parser.add_argument('--librashader-dll', required=True, type=Path)
    args = parser.parse_args()
    # Reject --pictures rather than place private art in an official managed package.
    exe = 'build/native/native.exe'
    basename, version = release_basename(exe)
    shaders = shader_files(args.librashader_dll)
    root = Path(OUT)
    parent = root.parent
    if parent.exists() or parent.is_symlink():
        check_stat(parent, True)
    else:
        parent.mkdir()
    archive = parent / (basename + '.zip')
    if args.zip:
        require(not archive.exists() and not archive.is_symlink(), 'Archive already exists; move it away')
    if root.exists() or root.is_symlink():
        check_stat(root, True)
        require(not list(root.iterdir()), 'Package directory is not empty; move it away before rebuilding')
    else:
        root.mkdir()
    expected = set()

    def add(src, dst):
        require(dst not in expected, 'Duplicate package destination: ' + dst)
        copy(src, OUT + dst)
        expected.add(dst)

    add(exe, 'SF3-PC-Origin.exe')
    for f in CONVERTER:
        name = 'converter/%s.py' % f
        add(name, name)
    python(OUT + 'converter/python/')
    # Independent expected interpreter inventory is computed from its deliberate
    # copy policy, not by accepting any files found within the output directory.
    base, v = Path(sys.base_prefix), '%d%d' % sys.version_info[:2]
    py = {'python.exe', 'python%s.dll' % v, 'python3.dll', 'LICENSE.txt',
          'python%s.zip' % v, 'python%s._pth' % v}
    py.update(f for f in ('vcruntime140.dll', 'vcruntime140_1.dll') if (base / f).exists())
    py.update(f + '.pyd' for f in PYD if (base / 'DLLs' / (f + '.pyd')).exists())
    py.update(f.name for f in (base / 'DLLs').glob('libffi*.dll'))
    expected.update('converter/python/' + f for f in py)
    for name in sorted(GAMES):
        add(name, name)
    for f in ('font12-OFL.txt', 'font12.bin', 'sc1jp.zh-TW.txt', 'sc2jp.zh-TW.txt',
              'sc3jp.zh-TW.txt', 'scpjp.zh-TW.txt'):
        add('lang/' + f, 'lang/' + f)
    for f in sorted(DOCS):
        add('docs/player/' + f, f)
    add('LICENSE', 'licenses/SF3-PC-Origin.txt')
    add('third_party/fidelityfx-fsr1/LICENSE.txt', 'licenses/AMD-FidelityFX-FSR1.txt')
    add('third_party/mmpx/LICENSE.txt', 'licenses/MMPX.txt')
    add('third_party/saturn-recomp/LICENSE', 'licenses/saturn-recomp.txt')
    add('third_party/saturn-recomp/THIRD_PARTY.md', 'licenses/saturn-recomp-third-party.txt')
    m = 'third_party/saturn-recomp/runtime/third_party/musashi/'
    add(m + 'readme.txt', 'licenses/musashi.txt')
    add(m + 'softfloat/README.txt', 'licenses/softfloat.txt')
    for f in ('font-ark-pixel-OFL.txt', 'font-cubic-11-OFL.txt', 'font-galmuri.txt', 'sfiii-native.txt'):
        add('docs/licenses/' + f, 'licenses/' + f)
    for src, dst in shaders.items():
        add(src, dst)
    rows, _ = inventory(root)
    require(set(rows) == expected, 'Unexpected package inventory')
    raw = canonical(version, rows)
    with (root / NAME).open('xb') as f:
        f.write(raw)
    verify_tree(root, raw)
    n = sum(size for size, _ in rows.values()) + len(raw)
    print(OUT, n >> 20, 'MB')
    if args.zip:
        # Create exclusively, then re-read actual archive independently of its
        # directory generation and verify each member's bytes.
        with zipfile.ZipFile(archive, 'x', zipfile.ZIP_DEFLATED) as z:
            for name in sorted(expected | {NAME}):
                z.write(root / name, TOP + name)
        with zipfile.ZipFile(archive) as z:
            actual_raw, actual_version, actual_rows, entries = validated_archive(z)
            require((actual_raw, actual_version, actual_rows) == (raw, version, rows), 'ZIP inventory mismatch')
            for name, (size, digest) in rows.items():
                with z.open(entries[name]) as f:
                    total = 0
                    h = hashlib.sha256()
                    while block := f.read(1 << 20):
                        total += len(block)
                        require(total <= size, 'ZIP payload exceeds manifest')
                        h.update(block)
                    require((total, h.hexdigest()) == (size, digest), 'ZIP payload mismatch: ' + name)
        print(archive)


if __name__ == '__main__':
    main()
