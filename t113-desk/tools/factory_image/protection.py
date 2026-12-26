"""Fail closed if a protected ARM build or its paired helper is stale."""
import hashlib, json, os, re

CATALOG_KEY = 'eb7449530342dd67bdb15bbb6202510ca337eaba4cb5540c69f70cb55d027e3d'
PREVIEW = '0.9.2-preview.1'

def configuration():
    key = os.environ.get('DSC_RELEASE_PUBLIC_KEY_HEX', '')
    version = os.environ.get('DSC_FACTORY_VERSION', '')
    if not key and not version:
        return {'protected': False, 'version': PREVIEW}
    if (not re.fullmatch('[0-9a-f]{64}', key) or len(set(bytes.fromhex(key))) < 8
            or key == CATALOG_KEY):
        raise ValueError('Set a distinct vendor Ed25519 public key, not the catalog key')
    if not re.fullmatch(r'(?:0|[1-9][0-9]{0,5})(?:\.(?:0|[1-9][0-9]{0,5})){2}', version):
        raise ValueError('Expected a stable DSC_FACTORY_VERSION: x.y.z')
    return {'protected': True, 'version': version, 'vendorPublicKey': key}

def identity(here, config):
    files = {}
    for name in ('t113-desk', 'dsc-update-helper'):
        body = (here/'arm'/name).read_bytes()
        if config['protected'] and config['vendorPublicKey'].encode() not in body:
            raise ValueError('Vendor key missing in '+name)
        if name == 't113-desk' and config['version'].encode()+b'\0' not in body:
            raise ValueError('Mismatched core version')
        files[name] = hashlib.sha256(body).hexdigest()
    # The TLS receiver is not a firmware verifier. Bind its digest to this
    # build without imposing the core/helper vendor-key check on it.
    files['side-screen'] = hashlib.sha256((here/'arm/side-screen').read_bytes()).hexdigest()
    return {**config, 'sha256': files}

def verify(here, config):
    if json.loads((here/'core-build.json').read_text()) != identity(here, config):
        raise ValueError('The selected core/helper do not match this factory configuration')
