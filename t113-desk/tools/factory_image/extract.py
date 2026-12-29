import hashlib,os,struct,sys,subprocess,json,tarfile,gzip
from pathlib import Path
if not __debug__:raise RuntimeError('Validation requires Python without -O')
root=Path(__file__).resolve().parents[3]
suffix=os.environ.get('DSC_FACTORY_SUFFIX','')
assert not suffix or (suffix.isascii() and suffix.isalnum() and len(suffix)<=24)
here=root/'tmp'/('dsc-factory-build'+('-'+suffix if suffix else ''))
here.mkdir(parents=True,exist_ok=True)
for key in ('TEMP','TMP','TMPDIR'):os.environ[key]=str(here)
basedir=Path(os.environ.get('DSC_TINA_BASE', Path.home() / 'T113S3-build'));src=basedir/'images/t113s3-uart3-bl-m8800ds2-ddr792.img'
sha=lambda b:hashlib.sha256(b).hexdigest()
basejson=json.loads((basedir/'logs/t113-wifi-u4-20261122-143702Z-verified-image.json').read_bytes())
base=here.parent/'dsc-image-1216'
bins=base/'bin';fs=base/'original.fex';orig=base/'original.tar'
