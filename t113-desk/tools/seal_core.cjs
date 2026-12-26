'use strict';
// Private release tooling. No signing or device secrets in the companion app.
const fs = require('node:fs');
const path = require('node:path');
const {gzipSync} = require('node:zlib');
const crypto = require('node:crypto');
const digest = bytes => crypto.createHash('sha256').update(bytes).digest('hex');
const versionOK = v => /^[A-Za-z0-9_.+-]{1,48}$/.test(v) && !['.', '..'].includes(v);
function seal(plain, base, version, key, signingKey) {
  if (!versionOK(base) || !versionOK(version) || base === version) throw Error('Expected distinct valid base and target versions');
  if (key.length !== 32 || signingKey.asymmetricKeyType !== 'ed25519' || signingKey.type !== 'private') throw Error('Expected a 32-byte device key and an Ed25519 signing key');
  if (plain.length < 84 || plain.length > 8388608-100 || plain.subarray(0,7).toString('hex') !== '7f454c46010101' ||
      ![2,3].includes(plain.readUInt16LE(16)) || plain.readUInt16LE(18) !== 40 || plain.readUInt32LE(20) !== 1 ||
      plain.readUInt16LE(40) !== 52 || plain.readUInt16LE(42) !== 32 || !plain.readUInt16LE(44) || plain.readUInt16LE(44)>128 ||
      plain.readUInt32LE(28)<52 || plain.readUInt32LE(28)+plain.readUInt16LE(44)*32>plain.length) throw Error('Expected an ARM32 executable within the device limit');
  const aad = Buffer.from('DSCENC01\nt113-s3\nbin/t113-desk\n'+base+'\n'+version+'\n');
  const nonce = crypto.randomBytes(12);
  const aes = crypto.createCipheriv('aes-256-gcm',key,nonce);
  aes.setAAD(aad);
  const body = Buffer.concat([Buffer.from('DSCENC01'),nonce,aes.update(plain),aes.final(),aes.getAuthTag()]);
  const hash = crypto.createHash('sha256').update(aad).update(body).digest();
  return Buffer.concat([body,crypto.sign(null,hash,signingKey)]);
}
function packageCore(image,baseVersion,version) {
  const header = Buffer.alloc(512);
  const oct = (at, size, n) => header.write(n.toString(8).padStart(size-1,'0')+'\0', at, size, 'ascii');
  header.write('t113-desk/bin/t113-desk'); oct(100,8,0o600); oct(108,8,0); oct(116,8,0);
  oct(124,12,image.length); oct(136,12,0); header.fill(32,148,156); header[156]=48;
  header.write('ustar\0'+'00',257); oct(148,7,header.reduce((n,b)=>n+b,0));
  const archive = gzipSync(Buffer.concat([header,image,Buffer.alloc((512-image.length%512)%512+1024)]));
  if(archive.length>8388608) throw Error('Archive exceeds device limit');
  const manifest={schemaVersion:1,kind:'device-runtime',targetModel:'t113-s3',version,payloadMode:'delta',baseVersion,
    archiveSha256:digest(archive),files:[{path:'bin/t113-desk',bytes:image.length,sha256:digest(image)}]};
  return {archive,manifest};
}
if (require.main===module) {
  const [binary,base,version,deviceFile,vendorFile,output]=process.argv.slice(2);
  if(!output || process.argv.length!==8) throw Error('Usage: node seal_core.cjs <arm-elf> <base> <target> <device.key> <private.pem> <new-dir>');
  const key=fs.readFileSync(deviceFile),pem=fs.readFileSync(vendorFile);
  try {
    const image=seal(fs.readFileSync(binary),base,version,key,crypto.createPrivateKey(pem));
    const {archive,manifest}=packageCore(image,base,version);
    fs.mkdirSync(output,{mode:0o700});
    fs.writeFileSync(path.join(output,'core.tar.gz'),archive,{flag:'wx'});
    fs.writeFileSync(path.join(output,'core.manifest.json'),JSON.stringify(manifest,null,2)+'\n',{flag:'wx'});
    console.log('Protected delta '+base+' → '+version+'  '+manifest.archiveSha256);
  } finally {key.fill(0);pem.fill(0);}
}
module.exports={seal,packageCore};
