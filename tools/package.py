"""Makes dist/SF3-PC-Origin/, what a player gets:  python -X utf8 tools/package.py
The program, the converter with its own copy of this computer's Python (PSF licence, which lets it be passed on), the
translation. Nothing of the game: every player's own discs are converted on the player's computer."""
import glob, os, py_compile, re, shutil, sys, zipfile
R = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); os.chdir(R)
OUT = 'dist/SF3-PC-Origin/'
CONVERTER = ('convert', 'analyze', 'emit', 'native', 'isa', 'image', 'media', 'faces', 'blood', 'portraits', 'update', 'say')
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
    return prefix + tag


def main():
    protected = ['discs', 'saves', 'settings.ini', 'games/imported', 'games/*.sf3', 'games/*.faces',
                 'games/*.blood', 'games/*.stage-*', 'games/*.rollback', 'games/*.new',
                 'logs', 'screenshots', 'update', 'settings.ini.new']
    for title in ('sc1jp', 'sc2jp', 'sc3jp', 'scpjp'):
        protected += ['games/' + title, 'games/' + title + '.stage-*', 'games/' + title + '.rollback']
    keep = [x for x in protected if glob.glob(OUT + x)]
    if keep: sys.exit('%s has a player\'s %s: move it away first' % (OUT, ', '.join(keep)))
    if os.path.isdir(OUT):
        # A player can add files anywhere. Never recursively replace a used directory.
        if os.listdir(OUT): sys.exit('Package directory is not empty; move it away before rebuilding.')
    exe = 'build/native/native.exe'
    basename = release_basename(exe)
    copy(exe, OUT + 'SF3-PC-Origin.exe')
    for f in CONVERTER: copy('converter/%s.py' % f, OUT + 'converter/%s.py' % f)
    python(OUT + 'converter/python/')
    for name in ('sc1jp', 'sc2jp', 'sc3jp', 'scpjp', 'portraits'):
        f = 'games/' + name + '.json'
        copy(f, OUT + f)
    for f in glob.glob('lang/*'):
        if not f.endswith('.pic') or '--pictures' in sys.argv: copy(f, OUT + f)     # title cards hold pictures of the game: for one's own use only
    for f in glob.glob('docs/player/*'): copy(f, OUT + os.path.basename(f))
    copy('LICENSE', OUT + 'licenses/SF3-PC-Origin.txt')
    # Preserve the exact managed-file inventory accepted by existing releases'
    # updater, while including the MIT notices for the linked FSR1 code.
    with open(OUT + 'licenses/SF3-PC-Origin.txt', 'ab') as notice, open('third_party/fidelityfx-fsr1/LICENSE.txt', 'rb') as fsr:
        notice.write(b'\n\n----- AMD FidelityFX FSR1 third-party notice -----\n\n' + fsr.read())
    with open(OUT + 'licenses/SF3-PC-Origin.txt', 'ab') as notice, open('third_party/mmpx/LICENSE.txt', 'rb') as mmpx:
        notice.write(b'\n\n----- MMPX third-party notice -----\n\n' + mmpx.read())
    copy('third_party/saturn-recomp/LICENSE', OUT + 'licenses/saturn-recomp.txt')
    copy('third_party/saturn-recomp/THIRD_PARTY.md', OUT + 'licenses/saturn-recomp-third-party.txt')
    m = 'third_party/saturn-recomp/runtime/third_party/musashi/'
    copy(m + 'readme.txt', OUT + 'licenses/musashi.txt'); copy(m + 'softfloat/README.txt', OUT + 'licenses/softfloat.txt')
    for f in glob.glob('docs/licenses/*'): copy(f, OUT + 'licenses/' + os.path.basename(f))
    bad = [f for f in glob.glob(OUT + '**/*', recursive=True) if f.lower().endswith(('.sf3', '.faces', '.blood', '.bup', '.bin', '.wav', '.cue', '.iso', '.img', '.state')) and os.path.basename(f) != 'font12.bin' or os.path.basename(f).lower() in ('media.txt', 'meta.dat', 'raw.dat')]
    if bad: sys.exit(str(bad))
    n = sum(os.path.getsize(f) for f in glob.glob(OUT + '**/*', recursive=True) if os.path.isfile(f))
    print(OUT, n >> 20, 'MB')
    if '--zip' in sys.argv:
        archive = 'dist/' + basename
        shutil.make_archive(archive, 'zip', 'dist', 'SF3-PC-Origin'); print(archive + '.zip')


if __name__ == '__main__':
    main()
