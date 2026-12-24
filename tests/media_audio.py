"""Windows, native test installation, imported Scenario 1 and an idle scene:
python tests/media_audio.py EXE Media.txt DUMP VBLANK [FIELDS]

Use a trusted --state-out dump, its actual VBlank and enough fields for two
passes. No input or CD reads should be due during the test. Runs the windowed
EXE twice with --save -, using temporary copies for the probe and local mixes.
The second run explicitly requests track 2 via the CD command registers.
This demonstrates the output path, not a game's choice to request playback.
"""
from pathlib import Path
import re, struct, subprocess, sys, tempfile, wave


def command_state(data):
    # v102 state.cpp / cdblock_state. Leave the play state, timing, queues,
    # SCSP and game code alone. Preload CR1..3; --write strobes CR4 next field.
    if data[:12] != struct.pack('<8sI', b'SATSTATE', 102):
        raise ValueError('expected a version 102 state dump')
    pos = 12
    while pos < len(data):
        n = data[pos]
        key = data[pos+1:pos+1+n]
        size, = struct.unpack_from('<Q', data, pos+1+n)
        pos += 9+n
        if key == b'cdblock':
            end = pos + size
            pos += 200 * 2360  # Block[200]
            for _ in range(25):  # free list, 24 partitions
                count, = struct.unpack_from('<Q', data, pos)
                if count > 200:
                    raise ValueError('invalid block list')
                pos += 8 + count * 4
            pos += 24 * 20 + 2 + 4  # filters, device, last buffer, HIRQ and mask
            if pos + 8 > end or end > len(data):
                raise ValueError('invalid CD state')
            copy = bytearray(data)
            struct.pack_into('<3H', copy, pos, 0x1000, 0x0200, 0x0100)
            return copy
        pos += size
    raise ValueError('no CD block')


def probe(exe, media, dump, at, fields=1073):
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        staged = root / 'command.state'
        staged.write_bytes(command_state(dump.read_bytes()))
        mixes = []
        for name, state in [('baseline', dump), ('controlled', staged)]:
            mix = root / (name + '.wav')
            cmd = [exe, '--game', media.with_name('sc1jp.sf3'), '--media', media,
                   '--state-in', state, '--vblanks', str(at+fields), '--input', '0:',
                   '--out', root, '--save', '-', '--trace', '--wav', mix]
            if state == staged:
                cmd += ['--write', '%d:25890024=00' % (at+1)]
            run = subprocess.run(cmd, cwd=root, capture_output=True, timeout=120, check=True)
            log = run.stderr.decode('utf-8', 'replace')
            print(name)
            for line in log.splitlines():
                if re.search(r'Local media:|CD-DA:|XAudio2:|sound device:', line):
                    print(line)
            if ('Local media:' not in log or not re.search(r'XAudio2: [1-9]\d* non-silent', log)
                    or 'VBlank limit' not in log):
                raise RuntimeError('check the media, sound device and run length')
            if state == staged:
                play = re.search(r'CD-DA: play track 2, FAD (\d+)-(\d+), repeat 1', log)
                if (not play or 'CD-DA: wrap FAD %s to %s' % (play[2], play[1]) not in log
                        or 'CD: play ended at FAD ' + play[2] not in log
                        or not re.search(r'CD-DA: [1-9]\d* non-silent', log)):
                    raise RuntimeError('use a longer idle interval or another scene')
            elif 'CD-DA: play' in log or 'CD-DA: 0 non-silent' not in log:
                raise RuntimeError('baseline already has CD audio')
            with wave.open(str(mix)) as wav:
                mixes.append(wav.readframes(wav.getnframes()))
        x, y = mixes
        if not x or len(x) != len(y) or x == y:
            raise RuntimeError('mixes are identical, empty or not aligned')
        print('different stereo frames', sum(x[i:i+4] != y[i:i+4] for i in range(0, len(x), 4)), 'of', len(x)//4)


if __name__ == '__main__':
    if len(sys.argv) not in (5, 6):
        sys.exit(__doc__)
    probe(*(Path(p).resolve() for p in sys.argv[1:4]), *map(int, sys.argv[4:]))
