"""Build an explicit, hash-verified DSC application binary update (not a disk image)."""
from pathlib import Path
import argparse
import hashlib
import io
import json
import re
import tarfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binary', type=Path, required=True)
    parser.add_argument('--base-version', required=True)
    parser.add_argument('--version', required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--card', action='append', default=[], help='Also include a bundled card by id (repeatable)')
    args = parser.parse_args()
    for version in (args.base_version, args.version):
        if not re.fullmatch(r'[A-Za-z0-9._+\-]{1,48}', version):
            parser.error('Versions must be explicit ASCII identifiers, at most 48 characters')
    payload = args.binary.read_bytes()
    if not (84 <= len(payload) <= 8 * 1024 * 1024 and payload[:6] == b'\x7fELF\x01\x01'
            and int.from_bytes(payload[18:20], 'little') == 40):
        parser.error('Expected a nonempty ARM32 little-endian ELF within 8 MiB')
    if args.version.encode() + b'\0' not in payload:
        parser.error('Requested runtime version is not present in this binary')
    payloads=[('bin/t113-desk',payload,0o755)]
    root=Path(__file__).resolve().parents[1]
    for card in dict.fromkeys(args.card):
        if not re.fullmatch(r'[a-z][a-z0-9-]{1,47}',card):
            parser.error('Invalid bundled card id')
        directory=root/'cards'/card
        meta=json.loads((directory/'manifest.json').read_text(encoding='utf-8'))
        if meta.get('id')!=card or meta.get('entry')!='card.lua':
            parser.error('Card manifest identity mismatch')
        for name,limit in (('manifest.json',32768),('card.lua',128*1024)):
            content=(directory/name).read_bytes()
            if not content or len(content)>limit:parser.error('Card exceeds package size bounds')
            payloads.append((f'cards/{card}/{name}',content,0o644))
    output = args.output.resolve()
    if not output.name.endswith('.tar.gz'):
        parser.error('The application archive must end in .tar.gz')
    sidecar = output.with_name(output.name[:-7] + '.manifest.json')
    if output.exists() or sidecar.exists():
        parser.error('Choose a new output path; existing packages are never overwritten')
    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open('xb') as stream:
        with tarfile.open(fileobj=stream, mode='w:gz', format=tarfile.USTAR_FORMAT) as archive:
            for relative,content,mode in payloads:
                entry = tarfile.TarInfo('t113-desk/'+relative)
                entry.size, entry.mode, entry.mtime = len(content), mode, 0
                archive.addfile(entry, io.BytesIO(content))
    manifest = {
        'schemaVersion': 1, 'kind': 'device-runtime', 'targetModel': 't113-s3',
        'version': args.version, 'payloadMode': 'delta', 'baseVersion': args.base_version,
        'archiveSha256': hashlib.sha256(output.read_bytes()).hexdigest(),
        'files': [{'path': relative, 'bytes': len(content), 'sha256': hashlib.sha256(content).hexdigest()} for relative,content,_ in payloads],
    }
    with sidecar.open('x', encoding='utf-8') as stream:
        json.dump(manifest, stream, ensure_ascii=False, indent=2)
        stream.write('\n')
    print(json.dumps({'archivePath': str(output), 'manifestPath': str(sidecar),
                      'archiveSha256': manifest['archiveSha256'], 'files': len(payloads),
                      'baseVersion': args.base_version, 'version': args.version}))


if __name__ == '__main__':
    main()
