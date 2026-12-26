"""Collect exact ELF dependencies from an existing Tina sysroot (Linux build host)."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess

def needed(path):
    output=subprocess.check_output(['readelf','-d',str(path)],text=True)
    return re.findall(r'Shared library: \[([^\]]+)\]',output)

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--binary',type=Path,required=True)
    p.add_argument('--sysroot',type=Path,required=True)
    p.add_argument('--output',type=Path,required=True)
    p.add_argument('--extra-lib-dir',type=Path,action='append',default=[])
    args=p.parse_args()
    args.output.mkdir(parents=True,exist_ok=True)
    pending=needed(args.binary)
    records=[]
    seen=set()
    while pending:
        name=pending.pop(0)
        if name in seen: continue
        seen.add(name)
        if not re.fullmatch(r'[A-Za-z0-9_.+\-]+',name): raise RuntimeError('Invalid SONAME')
        if name in {'libc.so','libc.so.6','libm.so','libm.so.6','libpthread.so','libpthread.so.0','libdl.so','libdl.so.2','librt.so','librt.so.1'}:
            continue
        source=next((folder/name for folder in [*args.extra_lib_dir,args.sysroot/'usr/lib',args.sysroot/'lib'] if (folder/name).exists()),None)
        if source is None: raise RuntimeError('Missing SDK library: '+name)
        if len(seen)>64: raise RuntimeError('Unexpected dependency tree')
        data=source.read_bytes()
        if data[:4]!=b'\x7fELF': raise RuntimeError('Not a shared ELF: '+name)
        shutil.copyfile(source,args.output/name)
        records.append({'file':name,'source':str(source.resolve()),'bytes':len(data),'sha256':hashlib.sha256(data).hexdigest()})
        pending.extend(needed(source))
    (args.output/'sdk-libraries.json').write_text(json.dumps(records,indent=2)+'\n')
    print(json.dumps({'libraries':len(records),'output':str(args.output.resolve())}))

if __name__=='__main__': main()
