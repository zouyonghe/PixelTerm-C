"""After make: python3 tests/audio_smoke.py (Python 3.11+, SDL3, ffmpeg)."""
import base64
import os
from pathlib import Path
import pty
import re
import select
import subprocess
import tempfile
import termios
import time


def check(path, mode):
    raw = path / (mode + '.raw')
    env = dict(os.environ, TERM='xterm-256color', SDL_AUDIO_DRIVER='disk',
               SDL_AUDIO_DISK_OUTPUT_FILE=str(raw))
    for key in ('SSH_CLIENT', 'SSH_CONNECTION', 'SSH_TTY', 'TMUX', 'STY'):
        env.pop(key, None)
    trace = mode.startswith('frames-')
    local = trace or mode in ('local', 'intro', 'tail')
    if trace:
        log = path / (mode + '.log')
        env.update(PIXELTERM_DEBUG_VIDEO='1', PIXELTERM_DEBUG_VIDEO_LOG=str(log))
    if not local:
        env['SSH_TTY'] = '/dev/pts/1'
    kitty = mode.startswith('ssh-kitty')
    if kitty:
        env.update(TERM='xterm-kitty', TERM_PROGRAM='kitty')
        env.pop('PIXELTERM_KITTY_SHM', None)
    reservations = 0
    master, slave = pty.openpty()
    termios.tcsetwinsize(slave, (60, 180) if kitty else (24, 80))
    output = bytearray()
    query = b'\x1b_Aa=q,i=1\x1b\\\x1b[c'
    replies = 0
    resume = mode.startswith('resume-')
    opened_at = None
    actions = [(0.9, b' '), (1.2, b' '), (1.7, b'\x1b[C')] if mode == 'bel2' else []
    if mode == 'ssh-kitty-timeout':
        actions = [(1.3, b' '), (1.6, b'\x1b[D')]
    if trace:
        actions = [(1.6, b' '), (2.0, b' ')]
    if mode == 'frames-seek':
        actions = [(0.8, b' '), (1.1, b'\x1b[C'), (1.8, b' '), (2.4, b'\x1b[C')]
    if mode in ('local', 'volume'):
        actions = [(0.6, b'\x1b[6~' * 21), (1.0, b'\x1b[5~' * 21),
                   (1.4, b'm'), (1.9, b'M')]
    protocol = 'kitty' if kitty else 'text'
    with subprocess.Popen(['bin/pixelterm', '--protocol', protocol, path / 'test.mp4'],
                          stdin=slave, stdout=slave, stderr=slave, env=env) as proc:
        try:
            start = time.monotonic()
            exiting = False
            while time.monotonic() - start < 5 and proc.poll() is None:
                if select.select([master], [], [], 0.05)[0]:
                    output.extend(os.read(master, 16384))
                if mode == 'ssh-kitty' and reservations < 2:
                    ids = re.findall(rb',I=(\d+);AAAAAA==', output)
                    if len(ids) > reservations:
                        os.write(master, b'\x1b_Gi=%d,I=%s;OK\x1b\\\x1b[0n' %
                                 (42 + reservations, ids[reservations]))
                        reservations += 1
                if output.count(query) > replies:
                    replies += 1
                    if resume or mode in ('bel2', 'delayed', 'opus', 'volume', 'gap'):
                        formats = b'opus' if mode == 'opus' else b'opus+s16le'
                        os.write(master, b'\x1b_Ai=1,v=1,d=play+capture,f=' + formats +
                                 b',r=48000,c=2,t=d+s;OK\x1b\\')
                    if mode != 'timeout':
                        os.write(master, b'\x1b[?1;2c')
                if mode == 'delayed' and b'\x1b_Aa=o,' in output:
                    opened_at = opened_at or time.monotonic()
                    if time.monotonic() - opened_at < 0.5:
                        assert b'\x1b_Aa=w,' not in output, 'audio played before its timestamp'
                if resume and opened_at is None and b'\x1b_Aa=w,' in output:
                    opened_at = time.monotonic()
                    actions = [(0.6, b' '), (0.9, b' ')]
                if actions and time.monotonic() - (opened_at or start) > actions[0][0]:
                    os.write(master, actions.pop(0)[1])
                if not exiting and time.monotonic() - start > (3.3 if resume or trace else 2.4):
                    exiting = True
                    os.write(master, b'\x1b')
            while select.select([master], [], [], 0)[0]:
                output.extend(os.read(master, 16384))
            assert proc.poll() == 0, output[-150:]
        finally:
            proc.kill()
            os.close(slave)
            os.close(master)
    assert bool(replies) == (not local), mode
    if mode == 'timeout':
        assert b'No BEL2' not in output
    if mode == 'ssh-kitty-timeout':
        assert len(re.findall(rb',I=\d+;AAAAAA==', output)) == 2
        # Chafa block glyphs above the footer prove the fallback painted video.
        rows = re.split(rb'\x1b\[(\d+);\d+H', output)
        assert any(int(row) < 60 and re.search(rb'\xe2[\x96\x97][\x80-\xbf]', content)
                   for row, content in zip(rows[1::2], rows[2::2])), 'missing text video'
        assert b'No BEL2' in output and b'\x1b_Ga=T' not in output and len(output) < 1_000_000, len(output)
    elif kitty:
        frames = re.findall(rb'a=T,f=24,s=(\d+),v=(\d+),c=\d+,r=\d+,i=(\d+),', output)
        assert len(frames) >= 3 and max(int(w)*int(h) for w, h, _ in frames) <= 320*180, frames[:3]
        assert all(a[2] != b[2] for a, b in zip(frames, frames[1:]))
        for image in (42, 43):
            assert output.count(b'a=d,d=I,i=%d,' % image) == 1
        assert b'No BEL2' in output and b't=s,' not in output
    if trace:
        _, before, after = log.read_text().split('play-start')
        def submitted(text):
            return [int(x) for x in re.findall(r'render-submit\s+a=(-?\d+)', text)]
        old, new = submitted(before), submitted(after)
        if mode == 'frames-seek':
            assert old and new and 5000 <= old[-1] < 6500, (mode, old[-3:], new[:5])
            assert new[-1] >= 10000, (old[-1], new[:3], new[-3:])
        # Under load the last rendered frame can lag the clock saved on pause.
        target = int(re.match(r'\s+a=(-?\d+)', after)[1])
        assert old and new and old[-1] <= target <= min(new), (mode, target, old[-3:], new[:5])
        # Resume decoding may take time. Compare the submitted frame with its selection clock.
        selection = after.split('render-submit', 1)[0]
        clock, pts = re.findall(r'\srender-time a=(-?\d+) b=(-?\d+)', selection)[-1]
        assert int(pts) == new[0], (mode, pts, new[0])
        assert new[0] - int(clock) <= (1000 if mode == 'frames-1' else 250), (mode, clock, new[0])
        print(mode, 'OK')
        return
    if local:
        assert raw.exists() and any(raw.read_bytes()), f'missing {mode} PCM'
        if mode == 'local':
            pcm = raw.read_bytes().strip(b'\0')
            # Both volume zero and mute must produce sustained silence between audible sections.
            assert len(re.findall(rb'\x00{38400,}', pcm)) == 2, 'local volume and mute'
        if mode in ('intro', 'tail'):
            # Count non-silent 10 ms blocks, excluding padding from the SDL disk driver.
            pcm = raw.read_bytes()
            blocks = sum(any(pcm[i:i + 1920]) for i in range(0, len(pcm), 1920))
            assert blocks >= 45, f'{mode} truncated: {blocks} audible blocks out of 60'
    else:
        assert not raw.exists(), 'opened server audio device'
    if resume:
        streams = output.split(b'\x1b_Aa=o,')[1:]
        assert len(streams) == 2, mode
        durations = []
        for stream in streams:
            chunks = re.findall(rb'\x1b_Aa=w,[^;]+;([^\x1b]+)\x1b\\', stream)
            durations.append(sum(len(base64.b64decode(c)) for c in chunks) / 192000)
        assert 1.1 < durations[1] < 1.75 and 1.8 < sum(durations) < 2.25, (mode, durations)
    elif mode == 'gap':
        assert b'\x1b_Aa=w,' in output, 'video EOF cut off the delayed audio track'
    elif mode == 'delayed':
        assert b'\x1b_Aa=w,' in output
    elif mode == 'volume':
        chunks = re.findall(rb'\x1b_Aa=w,[^;]+;([^\x1b]+)\x1b\\', output)
        audible = [any(base64.b64decode(chunk)) for chunk in chunks]
        assert audible and audible[0] and audible[-1] and audible.count(False) > 10, 'volume keys'
        assert sum(a and not b for a, b in zip(audible, audible[1:])) == 2, 'mute toggle'
    elif mode == 'bel2':
        assert replies == 1, f'expected cached BEL2 probe, got {replies}'
        assert output.count(b'\x1b_Aa=o,') == output.count(b'\x1b_Aa=x,') == output.count(b'\x1b_Aa=c,') == 3
        for stream in output.split(b'\x1b_Aa=o,')[1:]:
            before_close, after_close = stream.split(b'\x1b_Aa=x,')
            assert b'\x1b_Aa=w,' in before_close and b'\x1b_Aa=w,' not in after_close
            assert b'\x1b_Aa=c,' in after_close
        chunks = re.findall(rb'\x1b_Aa=w,[^;]+;([^\x1b]+)\x1b\\', output)
        assert chunks and max(map(len, chunks)) <= 4096
        pcm = b''.join(base64.b64decode(chunk, validate=True) for chunk in chunks)
        assert len(pcm) > 48000 and any(pcm)
    else:
        assert b'\x1b_Aa=o,' not in output and b'\x1b_Aa=w,' not in output
    print(mode, 'OK')


with tempfile.TemporaryDirectory() as tmp:
    directory = Path(tmp)
    subprocess.run(['ffmpeg', '-loglevel', 'error', '-f', 'lavfi', '-i', 'color=size=96x64',
                    '-f', 'lavfi', '-i', 'sine=frequency=310', '-t', '10', '-c:v', 'mpeg4',
                    '-c:a', 'aac', directory / 'test.mp4'], check=True)
    for case in ('volume', 'local', 'unsupported', 'timeout', 'opus', 'bel2'):
        check(directory, case)
    source = directory / 'test.mp4'
    original = source.rename(directory / 'original.mp4')
    subprocess.run(['ffmpeg', '-loglevel', 'error', '-f', 'lavfi', '-i', 'testsrc2=size=960x540',
                    '-i', original, '-map', '0:v', '-map', '1:a', '-t', '4', '-c:v', 'mpeg4',
                    '-c:a', 'copy', source], check=True)
    check(directory, 'ssh-kitty')
    check(directory, 'ssh-kitty-timeout')
    source.unlink()
    subprocess.run(['ffmpeg', '-loglevel', 'error', '-i', original, '-itsoffset', '1',
                    '-i', original, '-map', '0:v', '-map', '1:a', '-c', 'copy', source], check=True)
    check(directory, 'delayed')
    # One second of video frames spans two seconds. Audio starts inside the last half second.
    subprocess.run(['ffmpeg', '-y', '-loglevel', 'error', '-f', 'lavfi', '-i',
                    'color=size=96x64:rate=30:duration=1', '-itsoffset', '1.5', '-f', 'lavfi',
                    '-i', 'sine=frequency=310:duration=0.5', '-vf', r'setpts=PTS+gte(N\,15)/TB',
                    '-fps_mode', 'vfr', '-c:v', 'mpeg4', '-c:a', 'aac', source], check=True)
    check(directory, 'gap')
    # Audio lies entirely before the first video frame or inside the final frame.
    for mode, video_offset, audio_offset in [('intro', '1', '0'), ('tail', '0', '1.3')]:
        subprocess.run(['ffmpeg', '-y', '-loglevel', 'error', '-itsoffset', video_offset,
                        '-f', 'lavfi', '-i', 'color=size=96x64:rate=1:duration=2',
                        '-itsoffset', audio_offset, '-f', 'lavfi', '-i',
                        'sine=frequency=310:duration=0.6', '-fps_mode', 'vfr',
                        '-c:v', 'mpeg4', '-c:a', 'aac', source], check=True)
        check(directory, mode)
    for fps in (1, 2, 30):
        subprocess.run(['ffmpeg', '-y', '-loglevel', 'error', '-f', 'lavfi', '-i',
                        f'color=size=96x64:rate={fps}:duration=2', '-f', 'lavfi', '-i',
                        'sine=frequency=310:duration=2', '-c:v', 'mpeg4', '-c:a', 'aac', source],
                       check=True)
        check(directory, f'resume-{fps}')
    for fps, duration in [(30, 4), (1, 0.5), (30, 0.5)]:
        subprocess.run(['ffmpeg', '-y', '-loglevel', 'error', '-f', 'lavfi', '-i',
                        f'testsrc2=size=96x64:rate={fps}:duration=4', '-f', 'lavfi', '-i',
                        f'sine=frequency=310:duration={duration}', '-g', '300', '-c:v', 'mpeg4',
                        '-c:a', 'aac', source], check=True)
        check(directory, 'frames-long' if duration == 4 else f'frames-{fps}')
    subprocess.run(['ffmpeg', '-y', '-loglevel', 'error', '-f', 'lavfi', '-i',
                    'testsrc2=size=96x64:rate=30:duration=4', '-g', '300', '-c:v', 'mpeg4', source],
                   check=True)
    check(directory, 'frames-silent')
    subprocess.run(['ffmpeg', '-y', '-loglevel', 'error', '-f', 'lavfi', '-i',
                    'testsrc2=size=96x64:rate=30:duration=12', '-g', '300', '-bf', '2',
                    '-c:v', 'mpeg4', source], check=True)
    check(directory, 'frames-seek')
