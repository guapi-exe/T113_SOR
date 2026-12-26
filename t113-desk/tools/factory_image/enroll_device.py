"""One-time factory enrollment over a trusted physical USB cable.
No provisioning route exists in DSC, on the LAN or in the cloud service.
"""
import argparse, hashlib, json, os, re, secrets, socket, stat, struct, subprocess, time, urllib.request
from pathlib import Path


def require(ok, problem):
    if not ok:
        raise SystemExit(problem)


def sync_file(serial, remote, data=None, limit=8*1024*1024):
    # Tina's old adbd has SYNC but no exec-out or raw shell stdin. Do not
    # pass keys via argv, the pseudo-terminal, or an intermediate host file.
    require(re.fullmatch(r'[A-Za-z0-9_-]{1,80}',serial), 'Invalid USB serial')
    with socket.create_connection(('127.0.0.1',5037), timeout=15) as sock:
        def exact(n):
            buf = bytearray()
            while len(buf) < n:
                chunk = sock.recv(n-len(buf))
                require(chunk, 'USB transfer interrupted')
                buf.extend(chunk)
            return bytes(buf)
        for command in ('host:transport:'+serial,'sync:'):
            sock.sendall(('%04x'%len(command)+command).encode())
            require(exact(4)==b'OKAY','ADB device unavailable')
        def send(tag,buf):
            sock.sendall(tag+struct.pack('<I',len(buf))+buf)
        if data is not None:
            send(b'SEND',(remote+','+str(stat.S_IFREG|0o600)).encode())
            send(b'DATA',data)
            sock.sendall(b'DONE'+struct.pack('<I',int(time.time())))
            require(exact(8)==b'OKAY\0\0\0\0','Device refused enrollment file')
            return
        send(b'RECV',remote.encode())
        buf=bytearray()
        while True:
            tag,n=struct.unpack('<4sI',exact(8))
            if tag==b'DONE': return bytes(buf)
            require(tag==b'DATA' and 0<n<=65536 and len(buf)+n<=limit,'Invalid USB response')
            buf.extend(exact(n))


def install_once(serial, adb, key):
    folder='/etc/dsc'
    tmp='.enroll-'+secrets.token_hex(12)
    def shell(script):
        # Legacy shell exit codes are unreliable, so require a success sentinel.
        reply=adb('shell','set -eu\numask 077\n'+script+'\nprintf DSC_OK')
        require(reply.strip()==b'DSC_OK','Board rejected enrollment; inspect the local factory station')
    shell(f'''test ! -L {folder}
if [ ! -d {folder} ]; then mkdir -m 700 {folder}; fi
cd {folder}
test ! -e core.key
test ! -L core.key
test ! -e {tmp}
test ! -L {tmp}
chmod 700 {folder}''')
    try:
        sync_file(serial,folder+'/'+tmp,key)
        shell(f'cd {folder}\nchmod 600 {tmp}\nsync')
        require(secrets.compare_digest(key,sync_file(serial,folder+'/'+tmp,limit=32)), 'Key readback failed')
        shell(f'cd {folder}\ntest ! -e core.key\ntest ! -L core.key\nln {tmp} core.key\nsync')
    finally:
        shell(f'cd {folder}\nrm -f {tmp}\nsync')


def enroll(args):
    require(re.fullmatch(r'[0-9a-f]{32}', args.update_id), 'Invalid update ID')
    require(re.fullmatch(r'[A-Za-z0-9_-]{1,80}', args.serial), 'Use a local USB serial')
    build = json.loads((args.build/'core-build.json').read_text())
    require(build.get('protected') is True, 'Use the protected factory build')
    vault = args.vault.resolve(strict=True)
    require(not vault.is_relative_to(Path(__file__).resolve().parents[3]), 'Keep the vault outside the workspace')
    device_file = vault/(args.update_id+'.key')
    st = device_file.lstat()
    require(stat.S_ISREG(st.st_mode) and st.st_nlink == 1 and st.st_size == 32, 'Invalid device key file')
    if os.name == 'posix':
        for item in (st, vault.stat()):
            require(item.st_uid == os.getuid() and not item.st_mode & 0o077, 'Use an owner-only vault')

    def adb(*cmd):
        return subprocess.run([args.adb,'-s',args.serial,*cmd],stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE,check=True,timeout=30).stdout

    require(not os.environ.get('ADB_SERVER_SOCKET') and not os.environ.get('ANDROID_ADB_SERVER_PORT'),
            'Use the local USB ADB server on its default port')
    require(adb('get-state').strip()==b'device', 'Connect the factory device')
    # Verify factory assets and running files before any key material is read.
    for app in ('t113-desk', 'dsc-update-helper'):
        for directory in ('/opt/dsc/factory/bin/', '/mnt/UDISK/dsc-apps/current/bin/'):
            raw = sync_file(args.serial,directory+app)
            require(hashlib.sha256(raw).hexdigest() == build['sha256'][app], 'Unexpected board build')
    port = str(int(adb('forward','tcp:0','tcp:17832')))
    try:
        client = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        with client.open('http://127.0.0.1:'+port+'/v1/health',timeout=5) as response:
            identity = json.loads(response.read(32768))['deviceId']
        require(isinstance(identity, str) and identity and identity != 't113-desk','Invalid device identity')
        actual = hashlib.sha256(('dsc-firmware-device-v1\n'+identity).encode()).hexdigest()[:32]
        require(actual == args.update_id, 'Wrong screen: update ID mismatch')
    finally:
        adb('forward','--remove','tcp:'+port)
    if not args.install:
        print('Factory build and update ID match. Dry run: no key transferred.')
        return
    key = device_file.read_bytes()
    require(len(key)==32 and len(set(key)) >= 8, 'Invalid key')
    install_once(args.serial,adb,key)
    print('Enrollment complete. Verify protectedCore and provisioned after reconnecting.')


if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build',type=Path)
    parser.add_argument('vault',type=Path)
    parser.add_argument('update_id')
    parser.add_argument('--serial',required=True)
    parser.add_argument('--adb',default='adb')
    parser.add_argument('--install',action='store_true',help='Transfer a device key; otherwise read-only')
    enroll(parser.parse_args())
