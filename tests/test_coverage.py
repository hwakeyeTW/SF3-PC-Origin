"""No-game Windows test: native coverage must fail before loading a game or opening the Launcher.
Run from any directory: python -B tests/test_coverage.py PATH_TO_NATIVE_EXE
"""
import ctypes
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    exe = Path(sys.argv[1]).resolve(strict=True)
    # Local to this test process, inherited by its children; never change WER
    # or system settings, and never mask the subprocess return code.
    error_mode = ctypes.windll.kernel32.SetErrorMode
    previous = error_mode(0x8003)
    try:
        with tempfile.TemporaryDirectory(prefix='sf3-coverage-test-') as tmp:
            root = Path(tmp)
            report = root / 'coverage.txt'
            part = root / 'coverage.txt.part'
            game = str(root / 'absent.sf3')
            media = str(root / 'absent.txt')
            rejected = [
                ['--coverage', str(report)],
                ['--launcher', '--coverage', str(report)],
                ['--game', game, '--headless', '--trace', '--coverage', str(report), '--checkpoint', '1'],
                ['--game', game, '--media', media, '--headless', '--coverage', str(report)],
                ['--coverage', str(report), '--game', game, '--cue', media],
                ['--coverage'],
                ['--coverage', ''],
            ]

            def expect(args, diagnostic):
                p = subprocess.run([str(exe), *args], cwd=root,
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=10)
                if p.returncode != 2 or diagnostic not in p.stderr:
                    raise AssertionError((args[0], p.returncode, p.stderr.decode('utf8', 'replace')))
                if b'cannot be used' in p.stderr:
                    raise AssertionError('native game loader ran before coverage rejection')
                return p.stderr

            # Missing outputs must stay missing.
            for args in rejected:
                expect(args, b'--coverage is unsupported')
                if report.exists() or part.exists() or list(root.iterdir()):
                    raise AssertionError('unwanted output from rejection')
            # Existing outputs, including a partial file, must stay untouched.
            report.write_bytes(b'previous report sentinel')
            part.write_bytes(b'previous partial sentinel')
            for args in rejected:
                expect(args, b'--coverage is unsupported')
                if report.read_bytes() != b'previous report sentinel' or part.read_bytes() != b'previous partial sentinel':
                    raise AssertionError('coverage rejection replaced existing output')
                if set(root.iterdir()) != {report, part}:
                    raise AssertionError('unwanted output from rejection')
            # A quoted argument value is not a coverage option. The intentionally
            # invalid next flag makes this a noninteractive usage-error check.
            p = subprocess.run([str(exe), '--resume-label', '--coverage', '--game', game,
                                '--headless', '--unknown-option'], cwd=root,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=10)
            # The ordinary pre-main loader still attempts the deliberately
            # nonexistent game path. This distinguishes argument-value
            # handling in the early scan from a skipped loader.
            if (p.returncode != 2 or b'usage:' not in p.stderr or b'cannot be used' not in p.stderr
                    or b'--coverage is unsupported' in p.stderr):
                raise AssertionError('coverage falsely recognized as an option')
        print('15 native no-game coverage CLI checks passed; output sentinels retained')
    finally:
        error_mode(previous)


if __name__ == '__main__':
    main()
