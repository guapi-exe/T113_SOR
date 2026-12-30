"""Replay LT8911 logs against both panel workers without accessing a display."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

DEPLOY = Path(__file__).resolve().parents[2] / 'deploy'
LINK = 'LINK_VERIFIED=1 RBR=06 lanes=4 lane01=77 lane23=77 align=01\n'
ZERO = LINK + ''.join('MIPI sample=%d byteclock_st=00 measured_kHz=0 word_bytes=0 '
                      'dtype=00 active_lines=0 vtotal=0 pcr=00\n' % i for i in (1, 2, 3))
GOOD = LINK + ''.join('MIPI sample=%d byteclock_st=03 measured_kHz=101998 word_bytes=4096 '
                      'dtype=47 active_lines=1536 vtotal=1549 pcr=52\n' % i for i in (1, 2, 3))


def replay(args, worker, failure, success):
    script = worker.read_text(encoding='utf8')
    script = script.replace('base=/mnt/UDISK/side-screen', 'base=.').replace('/tmp/', './')
    script = script.replace('/sys/class/graphics/fb0/virtual_size', 'size').replace('/proc/uptime', 'uptime')
    script = script.replace('/etc/dsc-storage/', './absent/').replace('/proc/device-tree/', './absent/')
    script = script.replace('/sys/class/disp/disp/attr/sys', './lcd').replace('/sys/class/pwm/pwmchip0/pwm7', './pwm7')
    script = script.replace('set -eu', 'set -eu\npidof() { return 1; }\nsleep() { echo "$1" >> delays; }')
    assert 'base=.' in script and '/tmp/' not in script and '/etc/dsc-storage/' not in script
    env = os.environ.copy()
    if os.name == 'nt':
        env.update(PATH='/usr/bin:/bin', TMPDIR='.', TEMP='.', TMP='.')
    with tempfile.TemporaryDirectory(dir=args.work) as directory:
        wd = Path(directory)
        def write(name, text):
            (wd / name).write_text(text, encoding='utf8', newline='\n')
        def stub(name, text):
            write(name, '#!/bin/sh\n' + text + '\n')
            (wd / name).chmod(0o700)
        write('worker.sh', script)
        write('size', '2048,3072\n')
        write('uptime', '3.32 2.10\n')
        write('good', success)
        stub('lvgl-bridge', '''echo bridge >> trace
if [ -s nacks ]; then
    count=$(cat nacks)
    if [ "$count" -gt 0 ]; then
        echo $((count - 1)) > nacks
        echo 'PE12/SCL=1 PE13/SDA=1'
        echo 'I2C address byte 0x52 NACK'
        exit 1
    fi
fi
if [ -e again ]; then cat good; exit 0; fi
cat first
[ ! -e retry ] || touch again
[ -f healthy ]''')
        stub('dsc-splash', 'echo "$1" >> trace')
        stub('side-screen', 'if [ "$1" = ctl ]; then exit 1; fi\necho desktop >> trace')
        cases = 0
        def run(log, expected, status):
            nonlocal cases
            cases += 1
            write('first', log)
            write('trace', '')
            write('delays', '')
            result = subprocess.run([args.shell, 'worker.sh'], cwd=wd, env=env,
                                    capture_output=True, timeout=30)
            trace = (wd / 'trace').read_text().splitlines()
            assert (result.returncode, trace) == (status, expected), (worker, result, trace)
        (wd / 'healthy').touch()
        run(success, ['bridge', 'desktop'], 0)
        # A successful bridge process is not proof that the incoming
        # pixels are usable. Require three distinct, stable samples.
        for bad in [''.join(GOOD.splitlines(keepends=True)[:2]),
                    GOOD.replace('sample=3', 'sample=2'),
                    GOOD.replace('active_lines=1536', 'active_lines=1535', 1),
                    GOOD.replace('pcr=52', 'pcr=42', 1),
                    failure.replace('LINK_VERIFIED=1', 'LINK_VERIFIED=0'),
                    failure.split('MIPI sample=3')[0], failure.replace('measured_kHz=0', 'measured_kHz=42', 1)]:
            run(bad, ['bridge'] * 5, 4)
        (wd / 'healthy').unlink()
        (wd / 'retry').touch()
        run(failure, ['bridge', '--recover-dsi', 'bridge', 'desktop'], 0)
        (wd / 'retry').unlink()
        (wd / 'again').unlink()
        # Same boot, a second worker must not retrigger a reset or launch a blank UI.
        run(failure, ['bridge'] * 5, 4)
        # Real late-start fault: NACK through attempt 7, then eDP trains
        # with no MIPI input. Verify promptly even at the last retry.
        for nacks in (7, 16):
            (wd / 'dsc-dsi-restart').rmdir()
            (wd / 'retry').touch()
            write('nacks', str(nacks) + '\n')
            run(failure, ['bridge'] * (nacks + 1) + ['--recover-dsi', 'bridge', 'desktop'], 0)
            (wd / 'retry').unlink()
            (wd / 'again').unlink()
        (wd / 'dsc-dsi-restart').rmdir()
        write('nacks', '7\n')
        run(failure, ['bridge'] * 8 + ['--recover-dsi', 'bridge'], 4)
        write('nacks', '99\n')
        run(failure, ['bridge'] * 17, 4)
        (wd / 'dsc-dsi-restart').rmdir()
        (wd / 'healthy').touch()
        # On this cold boot the first eight ID reads failed. Bring up the
        # stalled host before the bridge responds, then verify actual input.
        write('lcd', '  err:0  skip:0  irq:0  vsync:0\n')
        write('nacks', '8\n')
        run(success, ['bridge', '--recover-dsi'] + ['bridge'] * 8 + ['desktop'], 0)
        assert sum(map(float, (wd / 'delays').read_text().split())) <= 4.01
        assert 'dsi-cold-no-irq' in (wd / 't113-boot.log').read_text()
        # A second worker must never repeat the early recovery.
        write('nacks', '1\n')
        run(success, ['bridge', 'bridge', 'desktop'], 0)
        (wd / 'dsc-dsi-restart').rmdir()
        logo = wd / 'absent/soc@3000000/disp@5000000/dsc,logo-v1'
        logo.parent.mkdir(parents=True)
        for guard in (logo, wd / 'pwm7'):
            guard.touch()
            write('nacks', '1\n')
            run(success, ['bridge', 'bridge', 'desktop'], 0)
            guard.unlink()
        for counter in [' irq:10 ', ' irq:01 ', 'unavailable']:
            write('lcd', counter + '\n')
            write('nacks', '1\n')
            run(success, ['bridge', 'bridge', 'desktop'], 0)
        write('lcd', ' irq:0 \n')
        (wd / 'healthy').unlink()
        (wd / 'retry').touch()
        run('PE12/SCL=1 PE13/SDA=1\nID OK\nI2C address byte 0x52 NACK\n', ['bridge', 'bridge', 'desktop'], 0)
        (wd / 'retry').unlink()
        (wd / 'again').unlink()
        write('nacks', '1\n')
        run(failure, ['bridge', '--recover-dsi'] + ['bridge'] * 4, 4)
        print(worker.relative_to(DEPLOY), f'{cases} cases passed', flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--shell', default='/bin/sh')
    parser.add_argument('--work', type=Path)
    parser.add_argument('--logs', type=Path, help='Optional directory with t113-side-link.5.log and proof.log')
    args = parser.parse_args()
    failure, success = ZERO, GOOD
    if args.logs:
        failure = (args.logs / 't113-side-link.5.log').read_text()
        success = (args.logs / 'proof.log').read_text()
    for worker in (DEPLOY / 'factory/start-panel.sh', DEPLOY / 'start-panel.sh'):
        replay(args, worker, failure, success)
