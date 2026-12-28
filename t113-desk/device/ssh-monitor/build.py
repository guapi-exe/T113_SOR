"""Cross-compile the SSH reader next to t113-desk. No private material in artifacts."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys


def build(dest: Path):
    src = Path(__file__).resolve().parent
    dest = dest.resolve()
    dest.parent.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, CGO_ENABLED='0', GOOS='linux', GOARCH='arm', GOARM='7', GOTOOLCHAIN='local')
    subprocess.run(['go', 'build', '-buildvcs=false', '-mod=readonly', '-tags=netgo,osusergo',
                    '-trimpath', '-ldflags=-s -w -buildid=', '-o', str(dest), '.'],
                   cwd=src, env=env, check=True)
    data = dest.read_bytes()
    if data[:5] != b'\x7fELF\x01' or data[18:20] != b'\x28\0' or b'/proc/net/dev' not in data:
        raise RuntimeError('Expected 32-bit ARM SSH monitor')
    # Ship the license of the toolchain and each external module used by the reader.
    paths = subprocess.check_output(['go', 'list', '-mod=readonly', '-m', '-f', '{{.Dir}}',
        'golang.org/x/crypto', 'golang.org/x/sys'], cwd=src, env=env, text=True).splitlines()
    sdk = subprocess.check_output(['go', 'env', 'GOROOT'], cwd=src, env=env, text=True).strip()
    notices = []
    for name, root in zip(('Go', 'golang.org/x/crypto', 'golang.org/x/sys'), [sdk, *paths], strict=True):
        notices.append(name + '\n\n' + (Path(root) / 'LICENSE').read_text(encoding='utf8'))
    dest.with_suffix('.LICENSE').write_bytes('\n'.join(notices).encode('utf8'))
    print(dest.name, len(data), hashlib.sha256(data).hexdigest())


if __name__ == '__main__':
    build(Path(sys.argv[1]))
