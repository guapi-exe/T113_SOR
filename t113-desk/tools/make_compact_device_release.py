"""Package a verified ARM release for the small writable volumes on a Tina board."""
import argparse
import hashlib
import json
import lzma
from pathlib import Path, PurePosixPath
import re
import struct
import tarfile

ROOT = Path(__file__).resolve().parents[1]
SYSTEM_LIBRARIES = {
    'libfreetype.so.6': '/usr/lib/libfreetype.so.6',
    'libasound.so.2': '/usr/lib/libasound.so.2',
    'libz.so.1': '/usr/lib/libz.so.1',
    'libbz2.so.1.0': '/usr/lib/libbz2.so.1.0',
    'libgcc_s.so.1': '/lib/libgcc_s.so.1',
}


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def compress(data):
    return lzma.compress(data, format=lzma.FORMAT_XZ, check=lzma.CHECK_CRC32,
                         filters=[{'id': lzma.FILTER_LZMA2, 'preset': 9,
                                   'dict_size': 4 * 1024 * 1024}])


def encode_package(files):
    payload = bytearray(b'DSCPK1\0\0' + struct.pack('<I', len(files)))
    if not 0 < len(files) <= 256:
        raise ValueError('Compact package supports 1 to 256 files')
    for path, (data, mode) in sorted(files.items()):
        encoded = path.encode('ascii')
        if (not re.fullmatch(r'[A-Za-z0-9._/-]+', path) or len(encoded) > 240
                or any(part in {'', '.', '..'} for part in path.split('/'))
                or len(data) > 16 * 1024 * 1024 or mode not in {0o644, 0o755}):
            raise ValueError(f'Unsupported compact file {path}')
        payload.extend(struct.pack('<HII', len(encoded), mode, len(data)))
        payload.extend(hashlib.sha256(data).digest())
        payload.extend(encoded)
        payload.extend(data)
    if len(payload) > 32 * 1024 * 1024:
        raise ValueError('Expanded package exceeds restore limit')
    return bytes(payload)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--archive', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--restore', type=Path, required=True)
    args = parser.parse_args()
    files = {}
    reused = []
    receiver = None
    with tarfile.open(args.archive) as archive:
        for member in archive:
            path = PurePosixPath(member.name)
            if path.parts[0] != 't113-desk' or not member.isfile():
                raise ValueError(f'Unexpected release entry {member.name}')
            relative = '/'.join(path.parts[1:])
            data = archive.extractfile(member).read()
            if relative.startswith('lib/') and path.name in SYSTEM_LIBRARIES:
                reused.append({'path': SYSTEM_LIBRARIES[path.name],
                               'bytes': len(data), 'sha256': sha256(data)})
            elif relative == 'bin/side-screen':
                receiver = data
            elif (relative.startswith(('cards/', 'assets/tmux/', 'licenses/'))
                  or relative in {'bin/t113-desk', 'bin/dsc-update-helper',
                                  'deploy/start-desk.sh', 'deploy/legacy-side-screen.sh',
                                  'lib/libcurl.so.4', 'assets/certs/cacert.pem',
                                  'THIRD-PARTY-NOTICES.md'}):
                files[relative] = (data, member.mode)
    if len(reused) != len(SYSTEM_LIBRARIES):
        raise ValueError('Full release must contain each reusable system library')
    for path in ('bin/t113-desk', 'bin/dsc-update-helper', 'lib/libcurl.so.4'):
        if path not in files:
            raise ValueError(f'Required runtime file missing {path}')
    if receiver is None:
        raise ValueError('Full release must contain the matching receiver')
    # The launcher can use the board's existing font without changing the full release.
    files['deploy/start-desk.sh'] = ((ROOT/'deploy/start-desk.sh').read_bytes().replace(b'\r\n', b'\n'), 0o755)
    files['THIRD-PARTY-NOTICES.md'] = ((ROOT/'THIRD-PARTY-NOTICES.md').read_bytes(), 0o644)
    for resource in ('binjgb/LICENSE','libxnes/LICENSE','skyemu/LICENSE','skyemu/BIOS-LICENSE'):
        files['licenses/'+resource] = ((ROOT/'vendor'/resource).read_bytes(), 0o644)
    files['licenses/xz-embedded/COPYING'] = ((ROOT/'vendor/xz-embedded/COPYING').read_bytes(), 0o644)
    files['licenses/xz-embedded/sources.json'] = ((ROOT/'vendor/xz-embedded/sources.json').read_bytes(), 0o644)
    raw = encode_package(files)
    runtime = compress(raw)
    native = compress(receiver)
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output/'runtime.xz').write_bytes(runtime)
    (args.output/'native.xz').write_bytes(native)
    restore = args.restore.read_bytes()
    if restore[:6] != b'\x7fELF\x01\x01' or int.from_bytes(restore[18:20], 'little') != 40:
        raise ValueError('Restore helper must be a little-endian ARM ELF')
    (args.output/'dsc-restore').write_bytes(restore)
    for source, target in [('compact-start.sh', 'start.sh'), ('compact-native.sh', 'side-screen')]:
        data = (ROOT/'deploy'/source).read_bytes().replace(b'\r\n', b'\n')
        (args.output/target).write_bytes(data)
    environment = (f"DSC_NATIVE_SHA256='{sha256(native)}'\n"
                   f"DSC_RUNTIME_SHA256='{sha256(runtime)}'\n")
    (args.output/'runtime.env').write_text(environment, encoding='ascii', newline='\n')
    manifest = {
        'schemaVersion': 1,
        'kind': 'compact-device-runtime',
        'sourceArchiveSha256': sha256(args.archive.read_bytes()),
        'runtime': {'bytes': len(runtime), 'expandedBytes': len(raw), 'sha256': sha256(runtime)},
        'native': {'bytes': len(native), 'expandedBytes': len(receiver), 'sha256': sha256(native),
                   'fileSha256': sha256(receiver)},
        'restore': {'bytes': len(restore), 'sha256': sha256(restore)},
        'bootstrap': [{'path': name, 'sha256': sha256((args.output/name).read_bytes())}
                      for name in ('start.sh', 'side-screen', 'runtime.env')],
        'systemLibraries': sorted(reused, key=lambda entry: entry['path']),
        'fontPath': '/rom/usr/res/font/PingFang_Bold.ttf',
        'files': [{'path': path, 'bytes': len(data), 'sha256': sha256(data), 'mode': mode}
                  for path, (data, mode) in sorted(files.items())],
    }
    (args.output/'compact-manifest.json').write_text(json.dumps(manifest, indent=2)+'\n', encoding='utf-8')
    print(json.dumps({'files': len(files), 'runtimeBytes': len(runtime),
                      'nativeBytes': len(native), 'restoreBytes': len(restore)}, indent=2))


if __name__ == '__main__':
    main()
