"""Build a deterministic receiver delta against one read-only DSC factory image.

The generated C include contains only lengths, offsets, a digest and deflated
changes. It is a private build artifact. Ship the launcher only to boards with
the corresponding factory image. No paths or settings are read from the board.
"""
import argparse
import hashlib
from collections import Counter
from pathlib import Path
import zlib

PAGE = 4096
LIMIT = 8 * 1024 * 1024


def delta(base, target):
    index = {}
    for i in range(0, len(base) - 15, 16):
        key = base[i:i + 16]
        if key in index:
            index[key] = None  # avoid repeated zero padding and common tables
        else:
            index[key] = i
    previous = 0
    stream = bytearray()
    offsets = []
    verified = bytearray()
    for start in range(0, len(target), PAGE):
        page = target[start:start + PAGE]
        votes = Counter()
        for j in range(0, len(page) - 15, 4):
            position = index.get(page[j:j + 16])
            if position is not None:
                votes[position - start - j] += 1
        shifts = [previous, 0, len(base) - len(target)] + [key for key, _ in votes.most_common(3)]
        bits = int.from_bytes(page, 'little')
        candidates = [(page.count(0), -1, page)]
        for shift in sorted(set(shifts)):
            offset = shift + start
            if offset < 0 or offset + len(page) > len(base):
                continue
            value = int.from_bytes(base[offset:offset + len(page)], 'little')
            patch = (bits ^ value).to_bytes(len(page), 'little')
            candidates.append((patch.count(0), offset, patch))
        _, offset, patch = max(candidates)
        if offset >= 0:
            previous = offset - start
        offsets.append(offset)
        stream.extend(patch)
        old = base[offset:offset + len(page)] if offset >= 0 else bytes(len(page))
        verified.extend(a ^ b for a, b in zip(old, patch))
    if verified != target:
        raise ValueError('Generated patch failed byte comparison')
    return offsets, zlib.compress(stream, 9)


def generate(path, base, target):
    for item in (base, target):
        if not 52 <= len(item) <= LIMIT or not item.startswith(bytes.fromhex('7f454c460101')) or item[18:20] != b'\x28\0':
            raise ValueError('Expected an ARM32 ELF receiver')
    offsets, blob = delta(base, target)
    sha = lambda data: hashlib.sha256(data).hexdigest()
    with path.open('w', encoding='ascii', newline='\n') as out:
        print(f'#define RX_BASE_BYTES {len(base)}\n#define RX_BYTES {len(target)}', file=out)
        print(f'#define RX_PAGE {PAGE}\n#define RX_SHA "{sha(target)}"', file=out)
        for var, kind, data in [('offsets', 'int32_t', offsets), ('changes', 'uint8_t', blob)]:
            print(f'static const {kind} {var}[]={{', file=out)
            for i in range(0, len(data), 24):
                print(','.join(map(str, data[i:i+24])) + ',', file=out)
            print('};', file=out)
    print('Factory', sha(base), 'target', sha(target), 'payload', len(blob)+len(offsets)*4)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('factory', 'receiver', 'include'):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    for source in (args.factory, args.receiver):
        if source.stat().st_size > LIMIT:
            parser.error('Receiver is too large')
        if args.include.exists() and source.samefile(args.include):
            parser.error('Include file must differ from both inputs')
    generate(args.include, args.factory.read_bytes(), args.receiver.read_bytes())
