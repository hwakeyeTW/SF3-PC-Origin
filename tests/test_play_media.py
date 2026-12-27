"""Offline contract for tests/play.py. No native executable, game data or HID required."""
import contextlib
import io
import json
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tempfile
from unittest.mock import patch


def main():
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix='sf3-play-test-') as tmp:
        scratch = Path(tmp)
        (scratch / 'tests').mkdir()
        script = scratch / 'tests/play.py'
        shutil.copy2(root / 'tests/play.py', script)
        # play.py resolves the public ID table relative to its own checkout.
        (scratch / 'converter').mkdir()
        for name in ('media.py', 'image.py', 'say.py'):
            shutil.copy2(root / 'converter' / name, scratch / 'converter' / name)
        (scratch / 'build').mkdir()
        (scratch / 'build/discs.txt').write_text(str(scratch), encoding='utf8')
        dest = scratch / 'arbitrary-generation'
        dest.mkdir()
        manifest = dest / 'Media.txt'

        def run(label, env, rc=0):
            result = subprocess.CompletedProcess([], rc, stderr=b'state: VBlank 20 to test.state\n')
            with patch.dict(os.environ, env, clear=True), patch.object(sys, 'path', sys.path[:]), \
                 patch.object(sys, 'argv', [str(script), '-', label, '20', '']), \
                 patch.object(subprocess, 'run', return_value=result) as child, \
                 contextlib.redirect_stdout(io.StringIO()):
                try:
                    runpy.run_path(str(script), run_name='__main__')
                    status = 0
                except SystemExit as exc:
                    status = exc.code
            return status, child

        def check(ok, detail):
            if not ok:
                raise AssertionError(detail)

        for title in ('sc1jp', 'sc2jp', 'sc3jp', 'scpjp'):
            desc = json.loads((root / 'games' / (title + '.json')).read_text(encoding='utf8'))
            header = 'SF3MEDIA1 {product} {version} 800 2352 1 '.format(**desc) + '0' * 64
            manifest.write_text(header + '\nEND\n', encoding='ascii')
            game = dest / (title + '.sf3')
            game.touch()  # stub only; the native runtime verifies the actual content/digest
            status, child = run(title, {'SF3_MEDIA': str(manifest), 'SF3_DISC': '1'})
            argv = child.call_args.args[0]
            check(status == 0 and child.call_count == 1 and
                  argv[1:5] == ['--game', str(game), '--media', str(manifest)] and '--cue' not in argv,
                  title + ' pairing')
            check((scratch / 'build/st' / (title + '.txt')).read_text() == '20', 'state marker')
        env = {'SF3_MEDIA': str(manifest)}
        status, child = run('child-failed', env, 7)
        check(status == 7 and child.call_count == 1 and
              not (scratch / 'build/st/child-failed.txt').exists(), 'failed child must not pass')
        game.unlink()
        status, child = run('missing', env)
        check(status != 0 and not child.called, 'missing sibling must not use other titles')
        for header in ('OTHER X V1 800 2352 1 X', 'SF3MEDIA1 GS-9188 V9.999 800 2352 1 X'):
            manifest.write_text(header + '\n', encoding='ascii')
            status, child = run('invalid', env)
            check(status != 0 and not child.called, 'unknown title/version must not launch')
        status, child = run('cue', {'SF3_DISC': '2', 'SF3_GAME': 'custom.sf3'})
        argv = child.call_args.args[0]
        check(status == 0 and '--media' not in argv and
              argv[3:5] == ['--cue', 'SHINING_FORCE_3_2.CUE'] and
              Path(argv[2]).name == 'custom.sf3', 'existing CUE diagnostic')
        # Spawn a real harmless interpreter: it rejects the game option. This
        # proves the launcher's nonzero status reaches the calling shell too.
        env = os.environ.copy()
        env.pop('SF3_GAME', None)
        env.pop('SF3_MEDIA', None)
        env['SF3_EXE'] = sys.executable
        wrapper = subprocess.run([sys.executable, '-B', str(script), '-', 'real-child', '1', ''],
                                 env=env, cwd=scratch, capture_output=True)
        inner = subprocess.run([sys.executable, '--cue'], capture_output=True)
        check(inner.returncode != 0 and wrapper.returncode == inner.returncode and
              (scratch / 'build/play/real-child/log.txt').exists(), 'actual subprocess status')
    print('4 imported pairs, 3 invalid media, simulated/real child failures and legacy CUE: OK')


if __name__ == '__main__':
    main()
