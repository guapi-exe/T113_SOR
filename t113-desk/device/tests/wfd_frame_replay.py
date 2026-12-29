"""Offline RTSP/RTP/TS regression using generated unprotected video only.

Run after building desk-wfd-media-tests. FFmpeg needs lavfi and libx264.
This deliberately avoids a Wi-Fi connection and the platform decoder.
"""
import argparse
from pathlib import Path
import subprocess
import tempfile


CASES = [(1280, 720, 60), (1920, 1080, 30), (1080, 1920, 30),
         (1920, 1200, 30), (1200, 1920, 30)]


def check(player, ffmpeg, folder, width, height, fps):
    video = folder / 'source.ts'
    clean = folder / 'clean.h264'
    dropped = folder / 'dropped.h264'
    count = fps * 2

    def ff(*args):
        return subprocess.check_output([ffmpeg, '-nostdin', '-v', 'error', *args])

    def pixels(src):
        result = ff('-xerror', '-threads', '2', '-i', src, '-map', '0:v:0',
                    '-pix_fmt', 'yuv420p', '-f', 'framehash', '-hash', 'sha256', '-')
        return [line.rsplit(b',', 1)[1].strip() for line in result.splitlines()
                if line and not line.startswith(b'#')]

    ff('-f', 'lavfi', '-i', f'testsrc2=size={width}x{height}:rate={fps}',
       '-frames:v', str(count), '-c:v', 'libx264', '-threads', '2',
       '-tune', 'zerolatency', '-bf', '0', '-refs', '1', '-g', str(fps // 2),
       '-preset', 'ultrafast', '-b:v', '6M', '-an', '-f', 'mpegts', video)
    # Negative count asks the test fixture to drop one packet after frame 2.
    for output, expected in ((clean, count), (dropped, -count)):
        subprocess.run([player, video, output, str(width), str(height), str(expected)],
                       check=True, timeout=30)
    source, intact, repaired = map(pixels, (video, clean, dropped))
    if len(source) != count or intact != source:
        raise RuntimeError(f'{width}x{height}: clean replay did not match every frame')
    ordered = iter(source)
    if not (fps <= len(repaired) < count and repaired[-fps:] == source[-fps:]
            and all(digest in ordered for digest in repaired)):
        raise RuntimeError(f'{width}x{height}: corrupt, repeated or out-of-order frame after loss')
    print(f'{width}x{height}: {count} clean, {len(repaired)} after loss; final second intact')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('player', type=Path, help='path to desk-wfd-media-tests')
    parser.add_argument('--ffmpeg', default='ffmpeg')
    args = parser.parse_args()
    for case in CASES:
        with tempfile.TemporaryDirectory(prefix='dsc-wfd-') as temp:
            check(args.player.resolve(strict=True), args.ffmpeg, Path(temp), *case)


if __name__ == '__main__':
    main()
