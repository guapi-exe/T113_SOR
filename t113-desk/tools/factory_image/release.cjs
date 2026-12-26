'use strict';
// Offline release workstation only. Never ships with DSC or the mobile app.
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const { seal, packageCore } = require('../seal_core.cjs');
const { sha, feedRE, verifyCore } = require('../../firmware-server/lib.cjs');
const ensure = (v, reason) => { if (!v) throw new Error(reason); };
const catalogue = 'eb7449530342dd67bdb15bbb6202510ca337eaba4cb5540c69f70cb55d027e3d';
function stable(s) {
  ensure(typeof s === 'string' && /^(?:0|[1-9]\d{0,5})(?:\.(?:0|[1-9]\d{0,5})){2}$/.test(s), 'Expected x.y.z');
  return s.split('.').reduce((v, part) => v * 1000000n + BigInt(part), 0n);
}
function rawPublic(key) {
  ensure(key.asymmetricKeyType === 'ed25519' && key.type === 'public', 'Expected an Ed25519 public key');
  const raw = key.export({format:'der', type:'spki'}).subarray(-32).toString('hex');
  ensure(raw !== catalogue, 'Use a vendor key distinct from the catalogue key');
  return raw;
}
function secretPath(file, dir) {
  const stat = fs.lstatSync(file);
  ensure(dir ? stat.isDirectory() : stat.isFile() && stat.nlink === 1, 'Invalid vault path');
  if (process.platform !== 'win32') ensure(!(stat.mode & 0o077) && stat.uid === process.getuid(), 'Use a private vault with owner-only permissions');
  const real = fs.realpathSync(file);
  const rel = path.relative(path.resolve(__dirname, '../../..'),real);
  ensure(rel.startsWith('..'+path.sep) || path.isAbsolute(rel), 'Keep production secrets outside the source tree');
  return real;
}
function devicePath(vault, id) {
  ensure(feedRE.test(id), 'Use the 32-character update ID shown in DSC');
  return path.join(secretPath(vault,true), id+'.key');
}
function createDevice(vault, id) {
  const file = devicePath(vault,id), key = crypto.randomBytes(32);
  try { fs.writeFileSync(file,key,{flag:'wx',mode:0o600,flush:true}); }
  finally { key.fill(0); }
}
function packageRelease(build,base,device,signer) {
  const meta = JSON.parse(fs.readFileSync(path.join(build,'core-build.json')));
  ensure(meta.protected === true && stable(meta.version) > stable(base), 'Require a newer protected build');
  const vendor = crypto.createPublicKey(signer);
  ensure(rawPublic(vendor) === meta.vendorPublicKey, 'The signer is not pinned in this image');
  ensure(device.length === 32 && new Set(device).size >= 8, 'Expected a unique 32-byte device secret');
  const binary = name => {
    const data = fs.readFileSync(path.join(build,'arm',name));
    ensure(sha(data) === meta.sha256[name] && data.includes(meta.vendorPublicKey), 'Changed build: '+name);
    return data;
  };
  binary('dsc-update-helper');
  const plain = binary('t113-desk');
  ensure(plain.includes(meta.version+'\0'), 'Version mismatch');
  const {archive,manifest} = packageCore(seal(plain,base,meta.version,device,signer),base,meta.version);
  const sidecar = Buffer.from(JSON.stringify(manifest,null,2)+'\n');
  const item = verifyCore(archive,sidecar,vendor);
  return {archive,sidecar,item};
}
function pack(build,base,vault,id,signingFile,output) {
  const key = fs.readFileSync(secretPath(devicePath(vault,id),false));
  let pem;
  try {
    pem = fs.readFileSync(secretPath(signingFile,false));
    const {archive,sidecar,item} = packageRelease(build,base,key,crypto.createPrivateKey(pem));
    const folder = path.join(output,id);
    fs.mkdirSync(folder,{mode:0o700});
    const settings={flag:'wx',mode:0o600,flush:true};
    fs.writeFileSync(path.join(folder,'core.tar.gz'),archive,settings);
    fs.writeFileSync(path.join(folder,'core.manifest.json'),sidecar,settings);
    console.log(item.baseVersion+' -> '+item.version+'  '+item.archiveSha256);
  } finally { key.fill(0); if(pem) pem.fill(0); }
}
if(require.main === module) {
  const [command, ...args] = process.argv.slice(2);
  if (command === 'public-key' && args.length === 1) {
    const file=fs.readFileSync(args[0],'utf8');
    ensure(file.startsWith('-----BEGIN PUBLIC KEY-----'), 'Use the public PEM');
    console.log(rawPublic(crypto.createPublicKey(file)));
  } else if (command === 'new-device' && args.length === 2) createDevice(...args);
  else if (command === 'pack' && args.length === 6) pack(...args);
  else throw Error('public-key <vendor.pub.pem> | new-device <vault> <update-id> | pack <build> <base> <vault> <update-id> <vendor.pem> <existing-output-dir>');
}
module.exports={packageRelease};
