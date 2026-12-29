"""Windows x64 developer prompt, from project root:

cl /nologo /std:c++20 /EHsc /O2 /utf-8 /Iruntime/include /FIcompat.h /Fobuild/test_media.obj /Febuild/test_media.exe tests/test_media.cpp
python tests/media_audio.py EXE Media.txt DUMP VBLANK [FIELDS]
python tests/media_audio.py EXE Media.txt DUMP VBLANK [FIELDS] --helper HELPER --game GAME.sf3 --force-exts

Use a trusted --state-out SATSTATE v102 or v103 dump and its actual VBlank, from the
same title and media. The CD audio queue must be idle. FIELDS defaults to
1073; choose enough fields for two passes of track 2 plus some margin.
--helper defaults to build/test_media.exe; --game defaults to the sibling
program inferred from the dump. Build helper and EXE from the same source.

Runs two private EXE copies with identical settings, --save -, and no WAV
export. Windows sound/window output is active; --volume defaults to 10%.
--force-exts explicitly sets both SCSP external CD sends in both runs
(use it when a scene does not enable the CD mixer). No player settings,
original media, or player saves are written. Do not interact with either
test window. Both tracks and state must come from your own legal local data.

This demonstrates a formal controlled CD command in the test harness and
numeric CD-to-SCSP/host-output evidence in the EXE, not the guest's choice
to play music, full gameplay, or audible speaker output.
python tests/media_audio.py --self-test
"""
from pathlib import Path
import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[1]
CD_PARTS = (b'cdblock', b'cddrive', b'cdpos', b'cdfs')
TITLE_IDS = ('sc1jp', 'sc2jp', 'sc3jp', 'scpjp')
MAGIC = struct.pack('<8sI', b'SATSTATE', 102)
MAGIC_CURRENT = struct.pack('<8sI', b'SATSTATE', 103)


def state_parts(data):
    if data[:12] not in (MAGIC, MAGIC_CURRENT):
        raise ValueError('expected a version 102 or 103 state dump')
    pos, parts = 12, {}
    while pos < len(data):
        n = data[pos]
        if not n or pos + 9 + n > len(data):
            raise ValueError('truncated state part header')
        key = bytes(data[pos + 1:pos + 1 + n])
        size, = struct.unpack_from('<Q', data, pos + 1 + n)
        pos += 9 + n
        if key in parts or size > len(data) - pos:
            raise ValueError('duplicate or truncated state part')
        parts[key] = (pos, size)
        pos += size
    if any(k not in parts for k in (*CD_PARTS, b'machine')):
        raise ValueError('required controller or machine part is missing')
    if data[:12] == MAGIC_CURRENT and b'room' not in parts:
        raise ValueError('version 103 room part is missing')
    return parts


def state_identity(data, parts):
    pos, size = parts[b'machine']
    if size < 40:
        raise ValueError('short machine part')
    identity = data[pos:pos + 32]
    for game_id in TITLE_IDS:
        desc = json.loads((ROOT / 'games' / (game_id + '.json')).read_text(encoding='utf-8'))
        if identity == (desc['product'] + ' ' + desc['version']).encode('ascii').ljust(32, b'\0'):
            return game_id, desc['scenario'], struct.unpack_from('<Q', data, pos + 32)[0]
    raise ValueError('dump is not from a supported title/version')


def prepare(helper, media, game, data, parts, scenario, clock_ns, root):
    for key in CD_PARTS:
        off, size = parts[key]
        (root / (key.decode('ascii') + '.in')).write_bytes(data[off:off + size])
    cmd = [helper, '--prepare-cdda', media, game, str(scenario), str(clock_ns)]
    run = subprocess.run(cmd, cwd=root, capture_output=True, timeout=30)
    found = re.fullmatch(r'prepared track 2, FAD (\d+)-(\d+), repeat 1, empty queue',
                         run.stdout.decode('utf-8', 'replace').strip())
    if run.returncode or not found:
        raise RuntimeError('controller preparation rejected (check helper, title/media pair and idle CDDA state)')
    start, end = map(int, found.groups())
    if end <= start:
        raise RuntimeError('invalid track 2 range')
    copy = bytearray(data)
    for key in CD_PARTS:
        off, size = parts[key]
        part = (root / (key.decode('ascii') + '.out')).read_bytes()
        if len(part) != size:
            raise RuntimeError('controller part length changed')
        copy[off:off + size] = part
    if copy == data or state_parts(copy) != parts or any(
            copy[off:off + size] != data[off:off + size]
            for key, (off, size) in parts.items() if key not in CD_PARTS):
        raise RuntimeError('unexpected state difference')
    return copy, start, end


def one_match(pattern, text, what):
    found = re.findall(pattern, text)
    if len(found) != 1:
        raise RuntimeError('missing or ambiguous ' + what)
    return found[0]


def metrics(log, at, fields):
    loaded = int(one_match(r'state: loaded .* at VBlank (\d+), going on at', log, 'loaded VBlank'))
    stopped = int(one_match(r'stopped \(VBlank limit\) after (\d+) VBlanks', log, 'stop VBlank'))
    if ('Local media:' not in log or loaded != at or stopped != at + fields
            or re.search(r'\b(?:FATAL|STALL)\b', log)):
        raise RuntimeError('wrong snapshot VBlank, media, or run length')
    cdda = int(one_match(r'CD-DA: (\d+) non-silent stereo frames into SCSP', log, 'CDDA total'))
    total, mixed, peak = one_match(
        r'sound: (\d+) samples, (\d+) not silent, the loudest ([\d.]+) of full scale', log, 'SCSP mix')
    xaudio = int(one_match(r'XAudio2: (\d+) non-silent stereo frames submitted', log, 'XAudio2 total'))
    blocks, gaps, dropped = map(int, one_match(
        r'sound device: (\d+) blocks of 10 ms, (\d+) gaps, (\d+) dropped', log, 'sound device'))
    if not blocks or not int(total) or int(mixed) > int(total) or xaudio > blocks * 441:
        raise RuntimeError('sound device or numeric trace incomplete')
    return dict(cdda=cdda, samples=int(total), mixed=int(mixed), peak=float(peak),
                xaudio=xaudio, blocks=blocks, gaps=gaps, dropped=dropped)


def validate_pair(log_base, log_play, base, play, start, end):
    if any('CD-DA: play track ' in log for log in (log_base, log_play)):
        raise RuntimeError('guest requested CD audio during the probe; choose another idle interval')
    if base['cdda'] or 'CD-DA: wrap ' in log_base:
        raise RuntimeError('baseline already has CD audio')
    prefix = r'^[ \t]*(?:\[[^\r\n]*\][ \t]+)?'
    wraps = list(re.finditer(prefix + r'CD-DA: wrap FAD ([0-9]+) to ([0-9]+)[ \t]*\r?$',
                            log_play, re.MULTILINE))
    endings = list(re.finditer(prefix + r'CD: play ended at FAD ([0-9]+)[ \t]*\r?$',
                              log_play, re.MULTILINE))
    if (log_play.count('CD-DA: wrap ') != 1 or len(wraps) != 1
            or tuple(map(int, wraps[0].groups())) != (end, start)
            or not any(int(m[1]) == end and m.start() >= wraps[0].end() for m in endings)):
        raise RuntimeError('controlled track did not wrap and end: use more FIELDS or another idle interval')
    validate_metrics(base, play, start, end)


def validate_metrics(base, play, start, end):
    # Start/stop VBlanks are already identical. The last sample can fall
    # on either side of a VBlank boundary; this is a count comparison,
    # not a sample-by-sample comparison.
    if abs(base['samples'] - play['samples']) > 1:
        raise RuntimeError('mix sample counts differ by more than one')
    if not (0 < play['cdda'] <= (end - start) * 588 * 2 and play['mixed'] and play['xaudio']):
        raise RuntimeError('CDDA, SCSP or host output evidence is incomplete')
    if ((base['mixed'], base['peak']) == (play['mixed'], play['peak'])
            or base['xaudio'] == play['xaudio']):
        raise RuntimeError('numeric mix/host difference is inconclusive; choose another scene or --force-exts')


def run_probe(exe, digest, media, game, state, at, fields, force_exts, volume, root):
    root.mkdir()
    clone = root / 'probe.exe'
    shutil.copyfile(exe, clone)
    if hashlib.sha256(clone.read_bytes()).digest() != digest:
        raise RuntimeError('test EXE copy does not match input')
    # Native config_load/save use the EXE's own path, not its working directory.
    (root / 'settings.ini').write_text(f'volume={volume}\nwindow=1\ndetail=1\nlang=0\nfaces=0\n',
                                      encoding='ascii')
    cmd = [clone, '--game', game, '--media', media, '--state-in', state, '--vblanks', str(at + fields),
           '--input', '0:', '--out', root, '--save', '-', '--trace']
    if force_exts:
        cmd += ['--write', f'{at + 1}:25b00217=ef,{at + 1}:25b00237=ff']
    env = os.environ.copy()
    env.pop('SF3_QUICK', None)
    run = subprocess.run(cmd, cwd=root, env=env, capture_output=True,
                         timeout=max(120, fields / 30 + 60))
    if run.returncode:
        raise RuntimeError(f'EXE probe failed (RC {run.returncode}); check the trusted input and sound device')
    return run.stderr.decode('utf-8', 'replace')


def probe(exe, media, dump, at, fields=1073, *, helper=ROOT / 'build' / 'test_media.exe',
          game=None, force_exts=False, volume=10):
    if at < 0 or fields <= 0 or not 1 <= volume <= 100:
        raise ValueError('need nonnegative VBLANK, positive FIELDS and volume 1-100')
    exe, media, dump, helper = (Path(p).resolve(strict=True) for p in (exe, media, dump, helper))
    digest = hashlib.sha256(exe.read_bytes()).digest()
    data = dump.read_bytes()
    parts = state_parts(data)
    game_id, scenario, clock_ns = state_identity(data, parts)
    game = Path(game or media.with_name(game_id + '.sf3')).resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix='sf3-media-audio-') as temp:
        root = Path(temp)
        prepared, start, end = prepare(helper, media, game, data, parts, scenario, clock_ns, root)
        controlled = root / 'controlled.state'
        controlled.write_bytes(prepared)
        print('track 2:', start, end, 'repeat 1; forced external sends:', force_exts)
        logs = []
        results = []
        for name, state in [('baseline', dump), ('controlled', controlled)]:
            log = run_probe(exe, digest, media, game, state, at, fields, force_exts, volume, root / name)
            result = metrics(log, at, fields)
            logs.append(log)
            results.append(result)
            print(name, result)
        validate_pair(*logs, *results, start, end)
        print('controlled CDDA, SCSP mix and XAudio2 submission evidence OK (not audible playback proof)')


def self_test():
    def part(key, content):
        return bytes([len(key)]) + key + struct.pack('<Q', len(content)) + content

    def fails(fn, *args):
        try:
            fn(*args)
        except (ValueError, RuntimeError):
            return
        raise RuntimeError('negative test unexpectedly accepted')

    chunks = b''.join(part(key, b'test') for key in CD_PARTS)
    for game_id in TITLE_IDS:
        desc = json.loads((ROOT / 'games' / (game_id + '.json')).read_text(encoding='utf-8'))
        machine = (desc['product'] + ' ' + desc['version']).encode('ascii').ljust(32, b'\0') + struct.pack('<Q', 123)
        state = MAGIC + chunks + part(b'machine', machine)
        if state_identity(state, state_parts(state)) != (game_id, desc['scenario'], 123):
            raise RuntimeError('title or clock test failed')
        fails(state_parts, state[:-1])
        fails(state_parts, state + part(b'cdblock', b'test'))
        fails(state_parts, state + part(b'machine', machine))
        fails(state_parts, struct.pack('<8sI', b'SATSTATE', 101) + state[12:])
        current = MAGIC_CURRENT + state[12:] + part(b'room', b'synthetic')
        if state_identity(current, state_parts(current)) != (game_id, desc['scenario'], 123):
            raise RuntimeError('version 103 title or clock test failed')
        fails(state_parts, MAGIC_CURRENT + state[12:])  # room is mandatory in 103
        fails(state_parts, struct.pack('<8sI', b'SATSTATE', 104) + current[12:])
        # Upstream 102 snapshots can already contain the optional room part.
        if b'room' not in state_parts(MAGIC + current[12:]):
            raise RuntimeError('legacy 102 room part was not retained')

    unknown = MAGIC + chunks + part(b'machine', bytes(40))
    fails(state_identity, unknown, state_parts(unknown))
    fails(state_parts, MAGIC + chunks)
    log = ('Local media: 2 tracks\nstate: loaded snapshot at VBlank 10, going on at 01234567\n'
           'stopped (VBlank limit) after 20 VBlanks\n'
           'sound: 100 samples, 0 not silent, the loudest 0.00 of full scale\n'
           'CD-DA: 0 non-silent stereo frames into SCSP\n'
           'XAudio2: 0 non-silent stereo frames submitted\n'
           'sound device: 1 blocks of 10 ms, 0 gaps, 0 dropped\n')
    controlled = log.replace('0 not silent', '50 not silent').replace('0.00 of', '0.20 of').replace(
        '0 non-silent', '50 non-silent') + 'CD-DA: wrap FAD 151 to 150\nCD: play ended at FAD 151\n'
    base, play = metrics(log, 10, 10), metrics(controlled, 10, 10)
    validate_pair(log, controlled, base, play, 150, 151)
    fails(metrics, log, 11, 10)
    fails(metrics, log.replace('XAudio2:', 'wrong:'), 10, 10)
    fails(metrics, log.replace('100 samples', 'bad samples'), 10, 10)
    fails(metrics, log.replace('sound: 100 samples, 0 not silent, the loudest 0.00 of full scale', ''), 10, 10)
    fails(validate_pair, log, controlled.replace('CD: play ended', 'missing'), base, play, 150, 151)
    fails(validate_pair, log, controlled.replace('to 150', 'to 1500'), base, play, 150, 151)
    fails(validate_pair, log, controlled.replace('ended at FAD 151', 'ended at FAD 1510'), base, play, 150, 151)
    fails(validate_pair, log, controlled, base, {**play, 'xaudio': base['xaudio']}, 150, 151)
    validate_metrics(base, {**play, 'samples': base['samples'] - 1}, 150, 151)
    validate_metrics(base, {**play, 'samples': base['samples'] + 1}, 150, 151)
    fails(validate_metrics, base, {**play, 'samples': base['samples'] - 2}, 150, 151)
    fails(validate_metrics, base, {**play, 'samples': base['samples'] + 2}, 150, 151)
    fails(validate_pair, log, controlled + 'CD-DA: play track 2', base, play, 150, 151)
    print('media_audio: four identities, state framing and numeric trace guards OK')


def main():
    if sys.argv[1:] == ['--self-test']:
        self_test()
        return
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('exe', type=Path)
    parser.add_argument('media', type=Path, metavar='Media.txt')
    parser.add_argument('dump', type=Path)
    parser.add_argument('vblank', type=int)
    parser.add_argument('fields', type=int, nargs='?', default=1073)
    parser.add_argument('--helper', type=Path, default=ROOT / 'build' / 'test_media.exe')
    parser.add_argument('--game', type=Path)
    parser.add_argument('--force-exts', action='store_true')
    parser.add_argument('--volume', type=int, default=10)
    args = parser.parse_args()
    try:
        probe(args.exe, args.media, args.dump, args.vblank, args.fields, helper=args.helper,
              game=args.game, force_exts=args.force_exts, volume=args.volume)
    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as e:
        sys.exit(f'media_audio: {e}')


if __name__ == '__main__':
    main()
