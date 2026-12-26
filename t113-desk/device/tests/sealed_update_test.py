"""Cross-check private Node packaging with the actual device C routine.

Run on a Linux build host with Node, a C compiler and OpenSSL development files.
The optional library argument allows checking a separately built native test library.
All keys are generated for this process only.
"""
import argparse, base64, ctypes, hashlib, io, json, subprocess, tarfile, tempfile, os
from pathlib import Path

root=Path(__file__).resolve().parents[2]
args=argparse.ArgumentParser(description=__doc__)
args.add_argument('--library',type=Path)
options=args.parse_args()
with tempfile.TemporaryDirectory() as build:
    lib=options.library
    if not lib:
        lib=Path(build)/'verify.so'
        subprocess.run(['cc','-std=c99','-fPIC','-shared','-Idevice/include','device/src/sealed_core.c','-lcrypto','-o',lib],cwd=root,check=True)
    fn=ctypes.CDLL(str(lib.resolve())).dsc_open_core
fn.argtypes=[ctypes.c_void_p,ctypes.c_size_t,ctypes.c_char_p,ctypes.c_char_p,ctypes.c_char_p,ctypes.c_char_p];fn.restype=ctypes.c_int
js="""
const {seal,packageCore}=require('./tools/seal_core.cjs'),crypto=require('node:crypto');
const {privateKey,publicKey}=crypto.generateKeyPairSync('ed25519');const key=crypto.randomBytes(32);
const plain=Buffer.alloc(1123);plain.write('7f454c46010101','hex');plain[16]=2;plain[18]=40;plain[20]=1;plain[28]=52;plain[40]=52;plain[42]=32;plain[44]=1;
const sealed=seal(plain,'1.2.0','1.3.0',key,privateKey);const {archive,manifest}=packageCore(sealed,'1.2.0','1.3.0');
const b64=b=>b.toString('base64');process.stdout.write(JSON.stringify({key:b64(key),plain:b64(plain),pub:b64(publicKey.export({format:'der',type:'spki'}).subarray(-32)),archive:b64(archive),manifest}));
"""
v=json.loads(subprocess.check_output(['node','-e',js],cwd=root)); key,plain,pub,archive=[base64.b64decode(v[x]) for x in ('key','plain','pub','archive')]
assert hashlib.sha256(archive).hexdigest()==v['manifest']['archiveSha256']
with tarfile.open(fileobj=io.BytesIO(archive),mode='r:gz') as tar:
    assert tar.getnames()==['t113-desk/bin/t113-desk']; image=tar.extractfile(tar.getnames()[0]).read()
assert hashlib.sha256(image).hexdigest()==v['manifest']['files'][0]['sha256'] and plain not in image
def check(data=image,k=key,p=pub,base=b'1.2.0',target=b'1.3.0',ok=False):
    buf=ctypes.create_string_buffer(data)
    assert fn(buf,len(data),base,target,p,k)==int(ok)
    if ok: assert buf.raw[20:20+len(plain)]==plain
check(ok=True);check(image[:-1]);check(plain);check(k=os.urandom(32));check(p=os.urandom(32));check(base=b'1.1.0');check(target=b'1.4.0');check(target=b'1.2.0')
for pos in (0,8,24,-80,-1):
    data=bytearray(image);data[pos]^=1;check(bytes(data))
print('Node release tool -> tar + hash -> C core verifier: 13/13 cases passed')
