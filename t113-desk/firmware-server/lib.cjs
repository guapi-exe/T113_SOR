'use strict';
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const {gunzipSync} = require('node:zlib');
const hosts = ['dsc.mcschematic.top', 'dsc.mcstool.com'];
const channels = ['stable', 'beta'];
const maxBytes = 8 * 1024 * 1024;
const sha = data => crypto.createHash('sha256').update(data).digest('hex');
const feedRE = /^[a-f0-9]{32}$/;
const versionRE = /^[a-zA-Z0-9_.+-]{1,48}$/;
const domain = 'dsc-firmware-catalog-v1\n';
const files = ['core.tar.gz', 'core.manifest.json'];
const production = {home: __dirname, store: '/mcs_data/DSC/firmware'};
const check = (ok, message) => { if (!ok) throw Error(message); };
const feedId = id => sha('dsc-firmware-device-v1\n' + id).slice(0,32);
function feedPath(paths, channel, id) {
  check(channels.includes(channel) && (feedRE.test(id) || id === 'empty'), 'Invalid feed');
  return path.join(paths.home,'state','feeds',channel + '-' + id + '.json');
}
const grantPath = (paths, id) => {
  check(/^[a-f0-9]{64}$/.test(id), 'Expected a grant ID');
  return path.join(paths.home,'state','grants',id + '.json');
};
function objectPath(paths, channel, name) {
  check(channels.includes(channel) && /^[a-zA-Z0-9_+.-]+\.enc$/.test(name), 'Invalid object');
  return path.join(paths.store,channel,name);
}
function verifyCore(archive, sidecar, vendorKey) {
  check(archive.length <= maxBytes && sidecar.length <= 16384, 'Package size exceeded');
  const m = JSON.parse(sidecar);
  const okVersion = v => typeof v === 'string' && versionRE.test(v) && !['.','..'].includes(v);
  check(okVersion(m.version) && okVersion(m.baseVersion) && m.baseVersion !== m.version, 'Invalid version');
  const hash = sha(archive);
  check(m.schemaVersion === 1 && m.targetModel === 't113-s3' && m.kind === 'device-runtime' &&
    m.payloadMode === 'delta' && m.archiveSha256 === hash && Array.isArray(m.files) && m.files.length === 1 &&
    Object.keys(m).length === 8, 'Invalid core manifest');
  const file = m.files[0];
  check(Object.keys(file).length === 3 && file.path === 'bin/t113-desk' && Number.isInteger(file.bytes) &&
    file.bytes >= 184 && file.bytes <= maxBytes, 'Invalid core file');
  // Accept the exact single-file ustar format produced by seal_core.cjs. Never extract paths.
  const tar = gunzipSync(archive,{maxOutputLength:maxBytes+2048});
  const field = (start,len) => tar.subarray(start,start+len).toString('latin1').replace(/\0+$/,'');
  const sum = tar.subarray(0,512).reduce((s,n,i)=> s+(i>=148&&i<156?32:n),0);
  check(tar.length === 1536 + Math.ceil(file.bytes/512)*512 && field(0,100) === 't113-desk/bin/t113-desk' &&
    field(124,12) === file.bytes.toString(8).padStart(11,'0') && field(148,7) === sum.toString(8).padStart(6,'0') && tar[155] === 32 &&
    tar[156] === 48 && field(257,6) === 'ustar' && !tar.subarray(345,500).some(Boolean) &&
    !tar.subarray(512+file.bytes).some(Boolean), 'Unexpected archive layout');
  const core = tar.subarray(512,512+file.bytes);
  check(core.subarray(0,8).equals(Buffer.from('DSCENC01')) && sha(core) === file.sha256, 'Invalid sealed core');
  const aad = 'DSCENC01\nt113-s3\nbin/t113-desk\n'+m.baseVersion+'\n'+m.version+'\n';
  const digest = crypto.createHash('sha256').update(aad).update(core.subarray(0,-64)).digest();
  check(vendorKey.asymmetricKeyType === 'ed25519' && crypto.verify(null,digest,vendorKey,core.subarray(-64)), 'Vendor signature mismatch');
  return {id:'core-'+hash.slice(0,32),version:m.version,baseVersion:m.baseVersion,targetModel:m.targetModel,
    kind:m.kind,payloadMode:m.payloadMode,archiveBytes:archive.length,archiveSha256:hash,manifestSha256:sha(sidecar)};
}
function sealObject(bytes, key, name) {
  const iv = crypto.randomBytes(12);
  const cipher = crypto.createCipheriv('aes-256-gcm',key,iv);
  cipher.setAAD(Buffer.from(name));
  return Buffer.concat([iv,cipher.update(bytes),cipher.final(),cipher.getAuthTag()]);
}
function openObject(bytes, key, name, expected) {
  const cipher = crypto.createDecipheriv('aes-256-gcm',key,bytes.subarray(0,12));
  cipher.setAAD(Buffer.from(name));
  cipher.setAuthTag(bytes.subarray(-16));
  const plain = Buffer.concat([cipher.update(bytes.subarray(12,-16)),cipher.final()]);
  check(sha(plain) === expected,'Invalid object');
  return plain;
}
module.exports = {hosts, channels, maxBytes, sha, domain, files, production, check, feedId, feedRE, feedPath, grantPath,
  objectPath, verifyCore, sealObject, openObject};
