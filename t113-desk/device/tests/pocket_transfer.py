"""Test paired Pocket HTTP on loopback using a disposable profile, no board required."""
import argparse
import hashlib
import json
from pathlib import Path
import secrets
import socket
import subprocess
import tempfile
import time
from urllib import request, error

ROOT = Path(__file__).resolve().parents[2]
BLOCK = 128 * 1024


def check(exe, work):
    key = secrets.token_hex(24)
    token = work / 'token'
    token.write_text(key, encoding='ascii')
    state = work / 'state'
    with socket.socket() as sock:
        sock.bind(('127.0.0.1', 0))
        address = 'http://127.0.0.1:%d/v1/pocket' % sock.getsockname()[1]
        port = str(sock.getsockname()[1])
    local = request.build_opener(request.ProxyHandler({}))

    def call(body=None, status=200, *, auth=True, origin=False):
        headers = {'Content-Type': 'application/json'}
        if auth:
            headers['Authorization'] = 'Bearer ' + key
        if origin:
            headers['Origin'] = 'http://localhost'
        raw = None if body is None else json.dumps(body, ensure_ascii=False).encode()
        try:
            response = local.open(request.Request(address, raw, headers), timeout=5)
        except error.HTTPError as exc:
            response = exc
        with response:
            assert response.status == status, (response.status, status)
            return json.load(response)

    def upload(name, data, *, replace=False, status=200, corrupt=False):
        digest = '0' * 64 if corrupt else hashlib.sha256(data).hexdigest()
        for offset in range(0, len(data), BLOCK):
            chunk = data[offset:offset + BLOCK]
            last = offset + len(chunk) == len(data)
            reply = call(dict(action='import', name=name, data=chunk.hex(), offset=offset,
                              size=len(data), sha256=digest, replace=replace), status if last else 200)
            if status == 200:
                assert reply == dict(received=offset + len(chunk), complete=last)

    process = subprocess.Popen([str(exe), '--headless', '--home', '--width', '320', '--height', '240',
                                '--cards', str(ROOT / 'cards'), '--state', str(state),
                                '--token-file', str(token), '--port', port], cwd=work)
    try:
        for _ in range(100):
            try:
                call(auth=False, status=401)
                break
            except error.URLError:
                time.sleep(.03)
        else:
            raise RuntimeError('test server unavailable')
        call(origin=True, status=403)
        assert call()['files'] == []
        # Synthetic cartridge header plus a non-aligned final block; never executed.
        data = bytearray(332768)
        data[0xb2] = 0x96
        data[0xbd] = (-0x19 - sum(data[0xa0:0xbd])) & 255
        name = '测试.gba'
        upload(name, data)
        upload(name, data[:256], status=409)
        upload(name, data[:256], replace=True, status=422, corrupt=True)
        assert (state / 'roms' / name).read_bytes() == data
        upload('../bad.gb', data[:256], status=400)
        upload('bad.exe', data[:256], status=400)
        upload('bad.jpg', bytes(200), status=422)
        upload('测试.png', (ROOT / 'desktop/src-tauri/icons/128x128.png').read_bytes())
        upload('测试.cht', b'02000000=01\n')
        files = call()['files']
        assert {row['name'] for row in files} == {name, '测试.png', '测试.cht'}
        assert not (state / 'roms/.pocket-incoming').exists()
        save = 'a' * 64 + '.2.dss'
        binary = bytes(range(256)) * 1301
        (state / 'pocket' / save).write_bytes(binary)
        (state / 'pocket/ignored.txt').write_text('exclude from backup')
        assert call()['saves'] == [{'name': save, 'size': len(binary)}]
        extra = ['a' * 64 + '.auto1.dss', 'b' * 64 + '.auto2.dss', 'pad-5-11667788-' + 'c' * 64 + '.json']
        for entry in extra + ['a' * 64 + '.auto3.dss', 'pad-5-11667788-' + 'x' * 64 + '.json']:
            (state / 'pocket' / entry).write_bytes(b'checkpoint')
        assert {r['name'] for r in call()['saves']} == {save, *extra}
        for entry in extra:
            reply = call(dict(action='backup', name=entry, offset=0, size=10))
            assert bytes.fromhex(reply['data']) == b'checkpoint'
        blocks = []
        for offset in range(0, len(binary), BLOCK):
            result = call(dict(action='backup', name=save, offset=offset, size=len(binary)))
            if not offset:
                assert result['sha256'] == hashlib.sha256(binary).hexdigest()
            blocks.append(bytes.fromhex(result['data']))
        assert b''.join(blocks) == binary
        call(dict(action='backup', name='../settings.json', offset=0, size=20), 400)
        print('PASS: authenticated uploads, overwrite protection, Unicode, backup integrity')
    finally:
        process.terminate()
        process.wait(timeout=5)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='dsc-pocket-') as directory:
        check(args.binary.resolve(), Path(directory))
