"""Canonical, bounded SF3 managed package manifest v1 (no transport authentication)."""
import hashlib
import os
import re
import stat
from pathlib import Path

NAME = 'package.manifest'
TOP = 'SF3-PC-Origin/'
MAX_MANIFEST = 65536
MAX_FILES = 128
MAX_ENTRIES = 256
MAX_BYTES = 300 << 20
MAGIC = 'SF3_MANAGED_MANIFEST_1'
DOCS = frozenset((
    '\u4f7f\u7528\u8aaa\u660e.txt', '\u5b89\u88dd\u8aaa\u660e.txt', '\u6388\u6b0a.txt',
    '\u4f7f\u3044\u65b9.txt', '\u30a4\u30f3\u30b9\u30c8\u30fc\u30eb\u30ac\u30a4\u30c9.txt',
    '\u30e9\u30a4\u30bb\u30f3\u30b9.txt',
))
GAMES = frozenset('games/' + name + '.json' for name in ('sc1jp', 'sc2jp', 'sc3jp', 'scpjp', 'portraits'))
ROOT_FILES = DOCS | {'SF3-PC-Origin.exe'} | GAMES
NAMESPACES = {'converter', 'lang', 'licenses', 'shader_runtime', 'shaders', 'docs'}
BOOTSTRAP = {'SF3-PC-Origin.exe', 'converter/update.py', 'converter/say.py', 'converter/convert.py',
             'converter/package_manifest.py', 'converter/python/python.exe', 'converter/python/python3.dll',
             'converter/python/LICENSE.txt'}
ABI = re.compile(r'converter/python/(python3[0-9]{1,2})\.(dll|zip|_pth)')
DECIMAL = re.compile(r'(?:0|[1-9][0-9]*)')
VERSION = re.compile(r'(?:0|[1-9][0-9]{0,9})(?:\.(?:0|[1-9][0-9]{0,9})){2}')
SHA = re.compile(r'[0-9a-f]{64}')
COMPONENT = re.compile(r'[A-Za-z0-9_-][A-Za-z0-9_.-]*')
DEVICE = re.compile(r'(?:con|prn|aux|nul|com[1-9]|lpt[1-9]|conin\$|conout\$)', re.I)
BAD_EXT = ('.sf3', '.faces', '.blood', '.bup', '.bin', '.wav', '.cue', '.iso', '.img', '.state', '.pic')
RESERVED = {'custom', 'mods', '__pycache__', 'settings.ini', 'shader-settings.ini', 'sf3-pc-origin.lock',
            'meta.dat', 'raw.dat', 'media.txt'}
TRANSIENT = ('.tmp', '.new', '.rollback')


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def valid_version(version):
    return VERSION.fullmatch(version) and all(int(x) <= 2147483647 for x in version.split('.'))


def allowed(path):
    if len(path.encode('utf-8')) > 240:
        return False
    if path in ROOT_FILES:
        return True
    parts = path.split('/')
    if not 2 <= len(parts) <= 8 or parts[0] not in NAMESPACES:
        return False
    for part in parts:
        lower = part.lower()
        if (not COMPONENT.fullmatch(part) or part.endswith('.') or DEVICE.fullmatch(part.split('.')[0])
                or lower in RESERVED or any(lower.endswith(t) or t + '.' in lower for t in TRANSIENT) or '.stage-' in lower
                or (lower.endswith(BAD_EXT) and path != 'lang/font12.bin')):
            return False
    return True


def validate_names(names):
    """The returned set contains exact ancestor spellings; aliases are rejected."""
    names = set(names)
    seen = {}
    dirs = set()
    for name in names:
        require(allowed(name), 'Forbidden managed path: ' + name)
        parts = name.split('/')
        for n in range(1, len(parts) + 1):
            p = '/'.join(parts[:n])
            key = p.casefold()
            require(key not in seen or seen[key] == p, 'Case alias: ' + p)
            seen[key] = p
            if n != len(parts):
                dirs.add(p)
    require(not (names & dirs), 'Managed path is also a directory')
    require(BOOTSTRAP <= names, 'Missing bootstrap file')
    triples = {}
    for name in names:
        m = ABI.fullmatch(name.casefold())
        if m:
            require(name == name.casefold(), 'Noncanonical Python ABI spelling')
            triples.setdefault(m[1], set()).add(m[2])
    require(len(triples) == 1 and next(iter(triples.values())) == {'dll', 'zip', '_pth'}, 'Invalid Python ABI triple')
    return dirs


def canonical(version, rows):
    """rows maps name -> (size, lowercase sha256)."""
    require(valid_version(version), 'Invalid manifest version')
    require(0 < len(rows) < MAX_FILES, 'Invalid file count')
    validate_names(rows)
    lines = [MAGIC, 'product=SF3-PC-Origin', 'channel=hwakeye-mod-v', 'version=' + version,
             'files=' + str(len(rows))]
    for name in sorted(rows, key=lambda p: p.encode('utf-8')):
        size, digest = rows[name]
        require(type(size) is int and 0 <= size <= MAX_BYTES and SHA.fullmatch(digest), 'Invalid file record')
        lines.append('%s\t%d\t%s' % (digest, size, name))
    raw = ('\n'.join(lines) + '\n').encode('utf-8')
    require(len(raw) <= MAX_MANIFEST and len(raw) + sum(size for size, _ in rows.values()) <= MAX_BYTES,
            'Manifest/package exceeds limit')
    return raw


def parse(raw):
    require(0 < len(raw) <= MAX_MANIFEST, 'Manifest size')
    lines = raw.decode('utf-8', errors='strict').split('\n')
    require(len(lines) >= 7 and lines[-1] == '' and lines[:3] ==
            [MAGIC, 'product=SF3-PC-Origin', 'channel=hwakeye-mod-v'], 'Unsupported manifest identity/schema')
    require(lines[3].startswith('version=') and lines[4].startswith('files='), 'Manifest headers')
    version = lines[3][8:]
    count = lines[4][6:]
    require(valid_version(version) and len(count) <= 3 and DECIMAL.fullmatch(count), 'Manifest version/count')
    require(0 < int(count) < MAX_FILES and int(count) == len(lines) - 6, 'Manifest count mismatch')
    rows = {}
    for line in lines[5:-1]:
        a = line.split('\t')
        require(len(a) == 3, 'Invalid manifest record')
        digest, length, name = a
        require(SHA.fullmatch(digest) and len(length) <= 9 and DECIMAL.fullmatch(length), 'Invalid manifest digest/size')
        require(name not in rows, 'Duplicate manifest path')
        rows[name] = (int(length), digest)
    require(canonical(version, rows) == raw, 'Noncanonical manifest')
    return version, rows


def check_stat(path, directory):
    s = path.lstat()
    require(not (getattr(s, 'st_file_attributes', 0) & 0x400) and
            (stat.S_ISDIR(s.st_mode) if directory else stat.S_ISREG(s.st_mode) and s.st_nlink == 1),
            'Not exclusive regular path: ' + str(path))
    return s


def file_record(path):
    before = check_stat(path, False)
    require(0 <= before.st_size <= MAX_BYTES, 'File exceeds limit')
    with path.open('rb') as f:
        digest = hashlib.sha256()
        size = 0
        while chunk := f.read(1 << 20):
            size += len(chunk)
            require(size <= before.st_size, 'File changed')
            digest.update(chunk)
    after = check_stat(path, False)
    require(size == before.st_size and (before.st_dev, before.st_ino, before.st_size, before.st_mtime_ns) ==
            (after.st_dev, after.st_ino, after.st_size, after.st_mtime_ns), 'File changed')
    return size, digest.hexdigest()


def inventory(root):
    root = Path(root)
    check_stat(root, True)
    files = {}
    dirs = set()
    def walk_error(error):
        raise error

    for folder, children, names in os.walk(root, followlinks=False, onerror=walk_error):
        f = Path(folder)
        for child in children:
            check_stat(f / child, True)
            dirs.add((f / child).relative_to(root).as_posix())
        for name in names:
            p = f / name
            key = p.relative_to(root).as_posix()
            require(len(files) < MAX_FILES, 'Too many files')
            files[key] = file_record(p)
    return files, dirs


def verify_tree(root, raw):
    version, rows = parse(raw)
    disk, dirs = inventory(root)
    expected = dict(rows)
    expected[NAME] = (len(raw), hashlib.sha256(raw).hexdigest())
    require(disk == expected and dirs == validate_names(rows), 'Package physical inventory mismatch')
    return version
