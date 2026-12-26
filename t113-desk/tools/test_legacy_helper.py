"""Exercise the optional adapter against a fake old CLI, never an actual board."""
from pathlib import Path
import os
import subprocess
import tempfile

ROOT=Path(__file__).resolve().parents[1]
FAKE='''#!/bin/sh
set -eu
base=$(dirname "$0")
if [ "${1:-}" != ctl ]; then echo started > "$base/mode"; exit 0; fi
test "${LD_LIBRARY_PATH:-}" != /desk-test-new-libraries || exit 9
case "$2" in
 status) test -f "$base/mode" && cat "$base/mode" ;;
 stop) rm -f "$base/mode" ;;
 usb|wifi) echo "$2" > "$base/mode" ;;
 *) exit 2 ;;
esac
'''

def main():
    if os.name!='posix':
        raise SystemExit('Run this shell adapter test on Linux')
    helper=ROOT/'deploy/legacy-side-screen.sh'
    with tempfile.TemporaryDirectory(prefix='desk-legacy-') as directory:
        root=Path(directory)
        program=root/'side-screen'
        program.write_text(FAKE)
        program.chmod(0o755)
        env=dict(os.environ,T113_SIDE_SCREEN_DIR=directory,
                 T113_DESK_ORIGINAL_LD_LIBRARY_PATH='',LD_LIBRARY_PATH='/desk-test-new-libraries')
        def run(mode,expected=0):
            process=subprocess.run(['sh',str(helper),mode],env=env,capture_output=True,text=True,timeout=5)
            assert process.returncode==expected,(mode,process.returncode,process.stderr)
        run('cards')
        run('wired')
        assert (root/'mode').read_text().strip()=='usb'
        run('wireless')
        assert (root/'mode').read_text().strip()=='wifi'
        run('cards')
        assert not (root/'mode').exists()
        run('invalid',2)
    print('Legacy helper checks passed: idempotent cards, start wired, switch wireless, stop, invalid mode.')

if __name__=='__main__': main()
