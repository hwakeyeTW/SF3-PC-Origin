"""Open an already authenticated release into a new, exclusive staging folder.
The native updater independently binds release version and verifies all staged bytes.
"""
import hashlib
import types
import os
import stat
import sys
import zipfile

# Only the two exact, manifest-verified local bootstrap modules are loaded.
# Do not add the user-writable converter directory to normal import search.
def _local_module(name):
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), name + '.py')
    # Compile the verified source directly; -B alone does not disable reading
    # an old unlisted __pycache__ entry.
    module = types.ModuleType(name)
    module.__file__ = path
    with open(path, 'rb') as f:
        exec(compile(f.read(), path, 'exec'), module.__dict__)
    return module

say = _local_module('say').say
pm = _local_module('package_manifest')
NAME, TOP, MAX_MANIFEST, MAX_FILES, MAX_ENTRIES, MAX_BYTES = (
    pm.NAME, pm.TOP, pm.MAX_MANIFEST, pm.MAX_FILES, pm.MAX_ENTRIES, pm.MAX_BYTES)
parse, require, validate_names, verify_tree = pm.parse, pm.require, pm.validate_names, pm.verify_tree


def validated_archive(z):
    entries = z.infolist()
    require(0 < len(entries) <= MAX_ENTRIES, 'ZIP entry count')
    files = [i for i in entries if not i.is_dir()]
    require(0 < len(files) <= MAX_FILES and sum(i.file_size for i in files) <= MAX_BYTES, 'ZIP expanded limits')
    seen = set()
    by_name = {}
    for i in entries:
        name = i.filename
        mode = stat.S_IFMT(i.external_attr >> 16)
        require(i.orig_filename == name and name.startswith(TOP) and
                i.compress_type in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED) and
                not (i.flag_bits & (1 | 32 | 64 | 8192)) and not (i.external_attr & 0x400) and
                not (not i.is_dir() and i.external_attr & 0x10),
                'Invalid ZIP member: ' + name)
        require((i.is_dir() and not i.file_size and mode in (0, stat.S_IFDIR)) or
                (not i.is_dir() and mode in (0, stat.S_IFREG)), 'Special ZIP entry: ' + name)
        identity = name.rstrip('/').casefold()
        require(identity not in seen, 'Duplicate ZIP path: ' + name)
        seen.add(identity)
        if not i.is_dir():
            by_name[name[len(TOP):]] = i
    require(NAME in by_name and 0 < by_name[NAME].file_size <= MAX_MANIFEST, 'Missing or oversized manifest')
    with z.open(by_name[NAME]) as stream:
        raw = stream.read(MAX_MANIFEST + 1)
        require(len(raw) == by_name[NAME].file_size and not stream.read(1), 'Manifest length mismatch')
    version, rows = parse(raw)
    require(set(by_name) == set(rows) | {NAME}, 'ZIP/manifest inventory mismatch')
    dirs = {TOP} | {TOP + name + '/' for name in validate_names(rows)}
    for i in entries:
        require(not i.is_dir() or i.filename in dirs, 'Unexpected ZIP directory: ' + i.filename)
    for name, (size, _) in rows.items():
        require(by_name[name].file_size == size, 'ZIP/manifest size mismatch: ' + name)
    return raw, version, rows, by_name


def main(path, to):
    with zipfile.ZipFile(path) as z:
        raw, version, rows, by_name = validated_archive(z)
        # Native owns/validates the staging parent. No adoption or overwrite of
        # existing staging, even if empty. Manifest first makes interrupted
        # payload extraction safely recoverable by its declared inventory.
        os.mkdir(to)
        temp = os.path.join(to, NAME + '.new')
        with open(temp, 'xb') as f:
            f.write(raw)
            f.flush()
            os.fsync(f.fileno())
        os.rename(temp, os.path.join(to, NAME))
        for n, (name, (size, expected)) in enumerate(rows.items()):
            f = os.path.join(to, *name.split('/'))
            os.makedirs(os.path.dirname(f), exist_ok=True)
            digest = hashlib.sha256()
            total = 0
            with z.open(by_name[name]) as a, open(f, 'xb') as b:
                while d := a.read(1 << 20):
                    total += len(d)
                    require(total <= size, 'ZIP payload exceeds declared size: ' + name)
                    b.write(d)
                    digest.update(d)
                require(total == size and digest.hexdigest() == expected, 'ZIP payload digest/size mismatch: ' + name)
                b.flush()
                os.fsync(b.fileno())
            print('PROGRESS', (n + 1) * 100 // len(rows), flush=True)
        require(verify_tree(to, raw) == version, 'Staging verification failed')


if __name__ == '__main__':
    try:
        if len(sys.argv) != 3:
            raise ValueError('Expected ZIP and new staging directory')
        main(*sys.argv[1:])
    except (TypeError, ValueError, OSError, zipfile.BadZipFile, RuntimeError, EOFError, NotImplementedError) as e:
        print('ERROR', say('更新套件驗證失敗：%s', '更新パッケージの検証に失敗しました：%s') % e, flush=True)
        sys.exit(1)
