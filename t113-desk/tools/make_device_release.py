"""Assemble a relocatable device package, never write a board or a disk image."""
import argparse
import hashlib
import io
import json
import re
from pathlib import Path
import tarfile

ROOT=Path(__file__).resolve().parents[1]

def require_arm_executable(path):
    with path.open('rb') as stream:
        header=stream.read(20)
    if len(header)<20 or header[:6]!=b'\x7fELF\x01\x01' or int.from_bytes(header[18:20],'little')!=40:
        raise ValueError(f'Expected a little-endian 32-bit ARM ELF at {path}')

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--binary',type=Path,required=True)
    p.add_argument('--receiver',type=Path,help='Include the matching wired/wireless side-screen receiver')
    p.add_argument('--update-helper',type=Path,help='Include an already-built matching ARM dsc-update-helper; never runs it')
    p.add_argument('--libs',type=Path,help='Directory containing collected SDK shared libraries')
    p.add_argument('--output',type=Path)
    args=p.parse_args()
    header = (ROOT/'device/include/desk.h').read_text(encoding='utf-8')
    version = re.search(r'^#define DESK_VERSION "([A-Za-z0-9.+_-]+)"', header, re.M)[1]
    args.output=args.output or ROOT/f'dist/t113-desk-{version}-arm-tina.tar.gz'
    require_arm_executable(args.binary)
    files=[(args.binary,'bin/t113-desk'), (ROOT/'device/README.md','docs/device-runtime.md')]
    if args.receiver:
        require_arm_executable(args.receiver)
        files.append((args.receiver,'bin/side-screen'))
    if args.update_helper:
        require_arm_executable(args.update_helper)
        files.append((args.update_helper,'bin/dsc-update-helper'))
    tmux_root=ROOT/'assets/tmux'
    if tmux_root.exists():
        if not (tmux_root/'run-tmux').is_file() or not (tmux_root/'usr/bin/tmux').is_file():
            raise ValueError('Private tmux runtime is incomplete: run-tmux and usr/bin/tmux are required')
        require_arm_executable(tmux_root/'usr/bin/tmux')
    for name in ('cards','assets','deploy','docs'):
        files.extend((f,str(f.relative_to(ROOT)).replace('\\','/')) for f in (ROOT/name).rglob('*') if f.is_file() and '__pycache__' not in str(f) and not (name=='cards' and f.relative_to(ROOT/name).parts[0] in ('conversations','stocks','audio')))
    files.extend((ROOT/name,name) for name in ('README.md','THIRD-PARTY-NOTICES.md'))
    files.extend((f,f.relative_to(ROOT).as_posix()) for f in (ROOT/'protocol').glob('*') if f.suffix in {'.ts','.json'} and 'snapshot' not in f.name)
    for folder in ('lua','lvgl','cjson','libvterm','binjgb','libxnes','skyemu','whale-on-desk','cortico-reference','xz-embedded'):
        for f in (ROOT/'vendor'/folder).glob('*'):
            if f.is_file() and any(k in f.name.upper() for k in ('LICENSE','LICENCE','COPYING')):
                files.append((f,'licenses/'+folder+'/'+f.name))
    files.append((ROOT/'vendor/sources.json','licenses/vendor-sources.json'))
    files.append((ROOT/'vendor/lua/doc/readme.html','licenses/lua/readme.html'))
    if args.receiver:
        files.append((ROOT/'tools/streaming/receiver/lz4/LICENSE.txt','licenses/receiver/LZ4-LICENSE.txt'))
        files.append((ROOT/'tools/streaming/receiver/README.md','docs/receiver.md'))
    for f in (ROOT/'vendor/https-deps').glob('*'):
        if f.is_file() and f.suffix in {'.txt','.json','.md','.asc'}:
            files.append((f,'licenses/https/'+f.name))
    for f in (ROOT/'vendor/sdk-licenses').glob('*'):
        if f.is_file(): files.append((f,'licenses/sdk/'+f.name))
    if args.libs:
        for f in args.libs.iterdir():
            if f.is_file():
                if f.name.startswith(('libc.','ld-musl','ld-linux')):
                    raise ValueError('Do not replace the system C runtime in this package')
                files.append((f,'lib/'+f.name))
    args.output.parent.mkdir(parents=True,exist_ok=True)
    manifest=[]
    with tarfile.open(args.output,'w:gz') as archive:
        for file,relative in sorted(files,key=lambda pair:pair[1]):
            data=file.read_bytes()
            if relative.endswith('.sh') or relative=='assets/tmux/run-tmux':
                data=data.replace(b'\r\n',b'\n')
            manifest.append({'path':relative,'bytes':len(data),'sha256':hashlib.sha256(data).hexdigest()})
            def mode(info):
                info.uid=info.gid=0; info.uname=info.gname=''; info.mtime=0
                executable=(relative.startswith('bin/') or relative.endswith('.sh')
                            or relative in {'assets/tmux/run-tmux','assets/tmux/usr/bin/tmux'})
                info.mode=0o755 if executable else 0o644
                return info
            # Package the bytes we hashed as regular files, including collected
            # shared libraries that may be symlinks in the build directory.
            info=mode(tarfile.TarInfo(name='t113-desk/'+relative))
            info.size=len(data)
            archive.addfile(info,io.BytesIO(data))
    manifest_path=args.output.with_suffix('').with_suffix('.manifest.json')
    manifest_path.write_text(json.dumps({'schemaVersion':1,'kind':'device-runtime','targetModel':'t113-s3',
                                        'version':version,'payloadMode':'full','baseVersion':None,
                                        'archiveSha256':hashlib.sha256(args.output.read_bytes()).hexdigest(),'files':manifest},indent=2)+'\n',encoding='utf-8')
    print(json.dumps({'archive':str(args.output.resolve()),'manifest':str(manifest_path.resolve()),'files':len(files),'bytes':args.output.stat().st_size},indent=2))

if __name__=='__main__': main()
