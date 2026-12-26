#!/usr/bin/env node
// Private build host only. Use a unique, nonidentifying feed path per device.
const fs = require('node:fs');
const crypto = require('node:crypto');
const path = require('node:path');
const assert = require('node:assert/strict');
const { seal, packageCore } = require('./seal_core.cjs');
function publish(elf, base, target, deviceKey, vendorKey, catalogueKey, prefix, output) {
  assert(vendorKey.asymmetricKeyType === 'ed25519' && catalogueKey.asymmetricKeyType === 'ed25519');
  assert(!crypto.createPublicKey(vendorKey).equals(crypto.createPublicKey(catalogueKey)), 'Use independent catalogue and image signing keys');
  const url = new URL(prefix);
  assert(url.protocol === 'https:' && !url.search && !url.hash && !url.username && !url.password && url.pathname.endsWith('/'), 'Expected an HTTPS directory ending in /');
  const {archive,manifest} = packageCore(seal(elf, base, target, deviceKey, vendorKey), base, target);
  const sidecar = Buffer.from(JSON.stringify(manifest,null,2)+'\n');
  const id='core-'+manifest.archiveSha256.slice(0,32);
  const archiveFile=id+'.tar.gz', manifestFile=id+'.manifest.json';
  const now = Date.now();
  const payload = JSON.stringify({schemaVersion:1,targetModel:manifest.targetModel,channel:'stable',
    issuedAt:new Date(now).toISOString(), expiresAt:new Date(now+7*86400000).toISOString(),
    releases:[{id, version:target, targetModel:manifest.targetModel, kind:manifest.kind,
      payloadMode:manifest.payloadMode,baseVersion:base,archiveUrl:new URL(archiveFile,url).href,
      manifestUrl:new URL(manifestFile,url).href,archiveBytes:archive.length,archiveSha256:manifest.archiveSha256,
      manifestSha256:crypto.createHash('sha256').update(sidecar).digest('hex')}]});
  const signatureHex = crypto.sign(null,Buffer.from('dsc-firmware-catalog-v1\n'+payload),catalogueKey).toString('hex');
  const catalog = JSON.stringify({algorithm:'ed25519',payload,signatureHex});
  fs.mkdirSync(output,{mode:0o700});
  for (const [name,data] of [[archiveFile,archive],[manifestFile,sidecar],['catalog.json',catalog]])
    fs.writeFileSync(path.join(output,name),data,{flag:'wx',mode:0o600});
  return crypto.createPublicKey(catalogueKey).export({format:'der',type:'spki'}).subarray(-32).toString('hex');
}
if (require.main === module) {
  const [binary,base,target,device,vendor,signer,prefix,out]=process.argv.slice(2);
  if (!out || process.argv.length!==10) throw Error('Usage: node publish_core_catalog.cjs <arm-elf> <base> <target> <device.key> <vendor.pem> <catalog.pem> <https-directory/> <new-output-dir>');
  const key=fs.readFileSync(device), vendorPem=fs.readFileSync(vendor), catalogPem=fs.readFileSync(signer);
  try {
    const pub=publish(fs.readFileSync(binary),base,target,key,crypto.createPrivateKey(vendorPem),crypto.createPrivateKey(catalogPem),prefix,out);
    console.log('DSC_FIRMWARE_PUBLIC_KEY='+pub);
  } finally { key.fill(0); vendorPem.fill(0); catalogPem.fill(0); }
}
module.exports={publish};
