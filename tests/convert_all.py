"""Batch import through the packaged Windows Launcher. No disc, GPU, or player data needed.

    python -X utf8 tests/convert_all.py --package <pristine-player-package>
    python -X utf8 tests/convert_all.py --package <package> mixed cancel again

By default only the SH-2 compilation callback is replaced in a disposable
copy. Toy CUEs, real media.install/export, the packaged EXE and its normal
validation, publication, cancellation, and recovery paths are exercised.
Use --real-cues CUE1 CUE2 CUE3 CUEP with 'four' for a separate real batch
in a new copy. These must be explicitly authorized QA copies. No drive scan,
existing installs, build/discs.txt, screenshot dependencies, or global settings.
"""
import argparse
import ctypes as C
import ctypes.wintypes as W
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

from test_media import fixture, media, toy_program

IDS = ('sc1jp', 'sc2jp', 'sc3jp', 'scpjp')
YES, NO, OK, CANCEL = 6, 7, 1, 2
u = C.WinDLL('user32', use_last_error=True)
k = C.WinDLL('kernel32', use_last_error=True)


def api(dll, name, result, *args):
    f = getattr(dll, name)
    f.restype, f.argtypes = result, args
    return f


find = api(u, 'FindWindowExW', W.HWND, W.HWND, W.HWND, W.LPCWSTR, W.LPCWSTR)
pidof = api(u, 'GetWindowThreadProcessId', W.DWORD, W.HWND, C.POINTER(W.DWORD))
item = api(u, 'GetDlgItem', W.HWND, W.HWND, C.c_int)
visible = api(u, 'IsWindowVisible', W.BOOL, W.HWND)
enabled = api(u, 'IsWindowEnabled', W.BOOL, W.HWND)
iswindow = api(u, 'IsWindow', W.BOOL, W.HWND)
post = api(u, 'PostMessageW', W.BOOL, W.HWND, W.UINT, W.WPARAM, W.LPARAM)
send = api(u, 'SendMessageTimeoutW', W.LPARAM, W.HWND, W.UINT, W.WPARAM, W.LPARAM,
           W.UINT, W.UINT, C.POINTER(C.c_size_t))
open_process = api(k, 'OpenProcess', W.HANDLE, W.DWORD, W.BOOL, W.DWORD)
wait_handle = api(k, 'WaitForSingleObject', W.DWORD, W.HANDLE, W.DWORD)
close_handle = api(k, 'CloseHandle', W.BOOL, W.HANDLE)


def check(ok, msg):
    if not ok:
        raise AssertionError(msg)


def until(fn, what, timeout=20):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        x = fn()
        if x:
            return x
        time.sleep(.04)
    raise TimeoutError(what)


def copy_package(pkg, out):
    # Copy only the player program, converter, language resources and configs
    # from a pristine package, not player installs, saves or settings.
    shutil.copy2(pkg / 'SF3-PC-Origin.exe', out)
    for name in ('converter', 'lang'):
        shutil.copytree(pkg / name, out / name)
    (out / 'games').mkdir()
    for g in (*IDS, 'portraits'):
        shutil.copy2(pkg / 'games' / (g + '.json'), out / 'games')


# This file is written only over convert.py in a disposable package copy.
# Use the real on-disk importer, except for producing a toy native program.
# Hold inside the callback to exercise cancelling an active converter.
STUB = """import json, os, sys, time
from pathlib import Path
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import media, native
from image import DiscError

game, cue, mode, root = sys.argv[1:]
assert mode == '--stage'
gid = Path(game).stem
def compile_toy(cfg, path, out, disc):
    with open('attempts.txt', 'a', encoding='ascii') as f:
        f.write(gid + '\\n')
    if os.getenv('SF3_TOY_FAIL') == gid:
        raise DiscError('synthetic-convert-failure-' + gid)
    if os.getenv('SF3_TOY_HOLD') == gid:
        Path('converter-pid.txt').write_text(str(os.getpid()), encoding='ascii')
        time.sleep(120)
        raise DiscError('test missed cancellation')
    Path(out).write_bytes(native.pack(json.loads(Path(cfg).read_text(encoding='utf-8')), []))
try:
    media.install(game, cue, mode, root, compile_toy)
except (DiscError, OSError, ValueError) as e:
    print('ERROR ' + str(e), flush=True)
    sys.exit(1)
"""


class Launcher:
    def __init__(self, path, inputs=(), **flags):
        # Strip inherited test switches; even a stale SF3_TEST_DRIVES must
        # never cause this test to inspect physical drives or player settings.
        env = {k: v for k, v in os.environ.items() if not k.startswith('SF3_')}
        env.update(SF3_TEST_DRIVES=str(path / 'empty-drive'), **flags)
        if inputs:
            env['SF3_LAUNCHER_ALL'] = '|'.join(str(c) for c in inputs)
        self.path = path
        self.p = subprocess.Popen([str(path / 'SF3-PC-Origin.exe')], cwd=path, env=env)
        try:
            self.h = self.wait(lambda: self.window('SF3-PC-OriginLauncher'), 'Launcher window')
        except BaseException:
            self.p.kill()
            self.p.wait()
            raise

    def window(self, cls):
        h = None
        while h := find(None, h, cls, None):
            p = W.DWORD()
            pidof(h, C.byref(p))
            if p.value == self.p.pid:
                return h

    def wait(self, fn, what, timeout=20):
        def live():
            check(self.p.poll() is None, 'unexpected Launcher exit while waiting for ' + what)
            return fn()
        return until(live, what, timeout)

    def box(self, answer, expect=(), timeout=20):
        h = self.wait(lambda: self.window('#32770'), 'Launcher dialog', timeout)
        # Lookup the dialog static by id; WM_GETTEXT can be sent cross-process.
        b = C.create_unicode_buffer(4096)
        def prompt():
            elem = item(h, 65535)
            return elem and send(elem, 13, len(b), C.addressof(b), 2, 1500, None) and b.value
        msg = self.wait(prompt, 'dialog message')
        for word in expect:
            check(word in msg, 'unexpected dialog: ' + msg)
        button = answer if item(h, answer) else CANCEL if answer == OK else 0
        check(button and post(h, 0x111, button, 0), 'cannot answer dialog')
        self.wait(lambda: not iswindow(h), 'dismiss dialog')
        return msg

    def done(self, states):
        self.wait(lambda: not visible(item(self.h, 300)) and all(
            bool(enabled(item(self.h, 100 + i))) == (gid in states)
            for i, gid in enumerate(IDS)), 'idle with expected playable titles')
        check(not self.window('#32770'), 'unexpected final dialog')

    def stop(self, strict):
        if self.p.poll() is None:
            post(self.h, 0x10, 0, 0)
            try:
                self.p.wait(3)
            except subprocess.TimeoutExpired:
                self.p.kill()
                self.p.wait(5)
                if strict:
                    raise AssertionError('Launcher did not exit after WM_CLOSE')
        if strict:
            check(self.p.returncode == 0, 'Launcher exit code ' + str(self.p.returncode))

    def __enter__(self):
        return self

    def __exit__(self, exc_type, _exc, _tb):
        self.stop(strict=exc_type is None)


def tree(path):
    return {p.relative_to(path).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in path.rglob('*') if p.is_file()}


def verify(path, titles):
    for gid in IDS:
        live = path / 'games' / gid
        check(live.exists() == (gid in titles), 'wrong publication: ' + gid)
        if live.exists():
            media.verify_export(live, gid)
            check((live / 'Data').is_dir(), 'missing Data')
        check(not (path / 'games' / (gid + '.sf3')).exists(), 'legacy flat executable')
        check(not (path / 'games' / (gid + '.rollback')).exists(), 'unexpected rollback')
    check(not (path / 'games/imported').exists(), 'obsolete layout created')
    check(not (path / 'discs').exists(), 'persistent disc images created')
    settings = (path / 'settings.ini').read_text(encoding='utf-8')
    check(not any(line.startswith('disc' + str(i) + '=') and line.partition('=')[2].strip()
                  for line in settings.splitlines() for i in range(1, 5)), 'persistent source CUE setting')


def seed(path, idx, cue):
    gid = IDS[idx]
    live = path / 'games' / gid
    live.mkdir()
    (live / (gid + '.sf3')).write_bytes(toy_program(gid))
    media.export(cue, live)
    (live / 'qa-preexisting.txt').write_text('retained on failure or cancellation', encoding='ascii')
    return tree(live)


def attempts(path):
    f = path / 'attempts.txt'
    return f.read_text(encoding='ascii').splitlines() if f.is_file() else []


def run(case, pkg, out, real=None):
    copy_package(pkg, out)
    g = out / 'games'
    (out / 'empty-drive').mkdir()
    ui = int(case == 'mixed')  # retain both of the player's UI languages
    (out / 'settings.ini').write_text(f'volume=0\nui={ui}\nlang={1-ui}\nupdate_check=0\n', encoding='ascii')
    if not real:
        (out / 'converter' / 'convert.py').write_text(STUB, encoding='utf-8')
        cues = []
        for gid in IDS:
            d = out / 'input' / gid
            d.mkdir(parents=True)
            cues.append(fixture(d, True, game_id=gid))
    else:
        cues = real
    if case == 'single':
        with Launcher(out, SF3_LAUNCHER_CUE=str(cues[0])) as l:
            l.done(IDS[:1])
        verify(out, IDS[:1])
    elif case == 'four':
        with Launcher(out, [cues[i] for i in (3, 1, 2, 0)]) as l:
            if real:
                l.wait(lambda: (g / 'scpjp/Media.txt').is_file() or l.window('#32770'),
                       'four real imports', timeout=2400)
                # Production overlays must both have been generated from the same installed files.
                if l.window('#32770'):
                    raise AssertionError('unexpected real batch warning')
                for dest in ('sc3jp.faces', 'sc2jp.blood'):
                    l.wait((g / dest).is_file, 'derived ' + dest, timeout=180)
            else:
                # Toy discs deliberately omit optional assets. These warnings may not disable a title.
                l.box(OK, ('4', '造型'), timeout=45)
            l.done(IDS)
        verify(out, IDS)
        if real:
            for script, dest, a, b in [('faces', 'sc3jp.faces', 2, 3), ('blood', 'sc2jp.blood', 1, 3)]:
                subprocess.run([str(out / 'converter/python/python.exe'), '-X', 'utf8', '-B',
                                str(out / ('converter/' + script + '.py')), '--check-local',
                                str(g / IDS[a] / 'Media.txt'), str(g / IDS[b] / 'Media.txt'), str(g / dest)], check=True)
        else:
            check(attempts(out) == list(IDS), 'not one conversion per title in title order')
    elif case == 'mixed':
        old = seed(out, 1, cues[1])
        with Launcher(out, [cues[2], out / 'broken.cue', cues[1], cues[0], cues[0]],
                      SF3_TOY_FAIL=IDS[1]) as l:
            l.box(YES, ('シナリオ2',))
            l.box(OK, ('synthetic-convert-failure-sc2jp', 'broken.cue', '同じディスク'))
            l.done(IDS[:3])
        verify(out, IDS[:3])
        check(tree(g / IDS[1]) == old and attempts(out) == list(IDS[:3]),
              'old installation changed or later conversions skipped after failure')
    elif case == 'again':
        old = seed(out, 0, cues[0])
        with Launcher(out, cues[:2]) as l:
            l.box(CANCEL, ('第一部',))
            l.done(IDS[:1])
        check(not attempts(out), 'preflight cancel ran converter')
        with Launcher(out, cues[:2]) as l:
            l.box(NO, ('第一部',))
            l.done(IDS[:2])
        verify(out, IDS[:2])
        check(tree(g / IDS[0]) == old and attempts(out) == [IDS[1]], 'skip-existing overwrote old install')
    elif case == 'cancel':
        old = seed(out, 1, cues[1])
        with Launcher(out, [cues[i] for i in (3, 1, 0)], SF3_TOY_HOLD=IDS[1]) as l:
            l.box(YES, ('第二部',))
            f = out / 'converter-pid.txt'
            pid = l.wait(lambda: f.exists() and f.read_text(encoding='ascii').strip(), 'active converter')
            h = open_process(0x00100000, False, int(pid))
            check(h, 'cannot watch test converter child')
            try:
                check(post(l.h, 0x111, 300, 0), 'cancel command not posted')
                l.done(IDS[:2])
                check(wait_handle(h, 3000) == 0, 'converter still running after cancellation')
            finally:
                close_handle(h)
        verify(out, IDS[:2])
        check(tree(g / IDS[1]) == old and attempts(out) == list(IDS[:2]), 'cancellation lost installed data or continued queue')
        # The child can be terminated after mkdir but before its cleanup. An
        # unpublished stage is not a successful install nor an active rollback.
        stages = list(g.glob('*.stage-*'))
        check(all(p.name.startswith(IDS[1] + '.stage-') for p in stages), 'stage owned by unexpected title')
        print('cancel: live titles, queued work and child exit verified; unpublished stages:', len(stages), flush=True)
    elif case == 'drives':
        with Launcher(out) as l:
            post(l.h, 0x111, 307, 0)
            l.box(OK, ('沒有找到',))
            l.done(())
            shutil.copytree(cues[0].parent, out / 'empty-drive', dirs_exist_ok=True)
            post(l.h, 0x111, 307, 0)
            l.box(CANCEL, ('下一片', '第二部'))
            l.done(IDS[:1])
        verify(out, IDS[:1])
    if case != 'cancel':
        check(not list(g.glob('*.stage-*')), 'transaction staging not cleaned')
    print('PASS', case, '(actual source)' if real else '(synthetic callback)', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--package', type=Path, required=True, help='pristine player package (never modified)')
    parser.add_argument('--work', type=Path, help='parent of newly created temporary test copies')
    parser.add_argument('--real-cues', nargs=4, type=Path, metavar=('SC1', 'SC2', 'SC3', 'SCP'),
                        help='explicitly authorized CUE file copies, only for the four case')
    parser.add_argument('cases', nargs='*', help='single, four, mixed, drives, cancel, again')
    args = parser.parse_args()
    cases = args.cases or (['four'] if args.real_cues else ['single', 'four', 'mixed', 'drives', 'cancel', 'again'])
    if set(cases) - {'single', 'four', 'mixed', 'drives', 'cancel', 'again'} or (args.real_cues and cases != ['four']):
        parser.error('unknown case, or --real-cues used with a case other than four')
    pkg = args.package.resolve(strict=True)
    real = [p.resolve(strict=True) for p in args.real_cues] if args.real_cues else None
    if args.work:
        work = args.work.resolve()
        if work == pkg or pkg in work.parents:
            parser.error('--work must be outside the source package')
        args.work.mkdir(parents=True, exist_ok=True)
    for case in cases:
        with tempfile.TemporaryDirectory(prefix='sf3-batch-' + case + '-', dir=args.work) as d:
            run(case, pkg, Path(d), real)


if __name__ == '__main__':
    main()
