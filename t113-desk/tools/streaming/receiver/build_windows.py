"""Build the ARM receiver with the existing Tina ABI inputs and Windows clang.

No device writes. The SDK inputs are read-only exports from the user's original
Tina build disk; this does not replace the board's decoder or C runtime.
"""
from pathlib import Path
import argparse,hashlib,json,os,shutil,struct,subprocess,sys
ROOT=Path(__file__).resolve().parents[3]
SOURCE=Path(__file__).resolve().parent
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--out',type=Path,default=ROOT/'.build/receiver-arm')
parser.add_argument('--ve-bench',action='store_true',help='Also build the no-display ARM decoder benchmark')
parser.add_argument('--reuse-font',action='store_true',help='Use the existing font_blob.h without regenerating it')
parser.add_argument('--inputs',type=Path,default=ROOT/'.build',help='Directory holding the exported SDK subtrees')
parser.add_argument('--compact-against',type=Path,help='Also build a delta launcher for this exact factory receiver')
args=parser.parse_args()
INPUTS=args.inputs.resolve()
OUT=args.out.resolve()
SDK=INPUTS/'home-charcoal/windows-cross-inputs'
EXPORTED=INPUTS/'receiver-sdk'
USR=EXPORTED/'Tina-Linux/out/t113-100ask/staging_dir/target/usr'
TLS=EXPORTED/'build-cache/ipad4-display/side-screen/third_party/tls'
LLVM=Path(os.environ['LOCALAPPDATA'])/'Android/Sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/windows-x86_64/bin'
if args.compact_against and args.compact_against.resolve().is_relative_to(OUT):
 raise SystemExit('Use a separate read-only factory input outside --out')
OUT.mkdir(parents=True,exist_ok=True)
def run(name,*args):subprocess.run([str(LLVM/(name+'.exe')),*map(str,args)],check=True)
if not args.reuse_font:
 subprocess.run([sys.executable,str(SOURCE/'make_font.py'),str(ROOT/'assets/fonts/NotoSansCJKsc-Regular.otf'),'0'],check=True)
else:
 assert (SOURCE/'font_blob.h').is_file()
flags=['--target=arm-linux-musleabihf','-mcpu=cortex-a7','-mfpu=neon-vfpv4','-mfloat-abi=hard','-marm','-fno-short-enums','-fno-pie','-O3','-DNDEBUG','-std=gnu99','-Werror=implicit-function-declaration','-nostdlibinc','-isystem',SDK/'include']
for p in [SOURCE,SOURCE/'lz4',TLS/'include',USR/'include',USR/'include/allwinner/include',ROOT/'vendor/t113-uapi']:flags+=['-I',p]
objects=[]
for src in [SOURCE/'screen.c',SOURCE/'video.c',SOURCE/'monitor.c',SOURCE/'native_scanout.c',SOURCE/'lz4/lz4.c']:
 target=OUT/(src.stem+'.o');run('clang',*flags,'-c',src,'-o',target);objects.append(target)
# GNU's old private CRT names must be hidden in link-time copies for lld.
for name in ['libvdecoder.so','libvideoengine.so','libMemAdapter.so']:
 data=bytearray((USR/'lib'/name).read_bytes());assert data[:6]==b'\x7fELF\x01\x01'
 start=struct.unpack_from('<I',data,32)[0];size,count=struct.unpack_from('<HH',data,46)
 sections=[struct.unpack_from('<10I',data,start+i*size) for i in range(count)]
 for section in sections:
  if section[1]!=11:continue
  strings=sections[section[6]][4]
  for i in range(section[7],section[5]//section[9]):
   offset=section[4]+i*section[9]
   if data[offset+12]>>4:continue
   begin=strings+struct.unpack_from('<I',data,offset)[0];symbol=bytes(data[begin:data.index(0,begin)])
   assert symbol in (b'_init',b'_fini'),symbol
   data[offset+12]=16|(data[offset+12]&15);data[offset+13]=(data[offset+13]&252)|2
 (OUT/name).write_bytes(data)
lib=SDK/'lib';target=OUT/'side-screen'
def link_arm(target,objects):
 run('ld.lld',*(['--gc-sections'] if target.name=='ve_bench' else []),'-m','armelf_linux_eabi','--dynamic-linker','/lib/ld-musl-armhf.so.1','--dynamic-list='+str(SOURCE/'cedar-exports.list'),'--hash-style=both','--build-id=sha1','--eh-frame-hdr','-z','noexecstack','-o',target,lib/'crt1.o',lib/'crti.o',lib/'crtbegin.o',*objects,'--start-group',TLS/'lib/libssl.a',TLS/'lib/libcrypto.a',lib/'libgcc.a','--end-group','--allow-shlib-undefined','--as-needed','-L'+str(OUT),'-L'+str(INPUTS/'https-arm/lib'),'-L'+str(lib),'-l:libvdecoder.so','-l:libvideoengine.so','-l:libMemAdapter.so','-l:libz.so.1','-l:libgcc_s.so.1','-l:libc.so',lib/'crtend.o',lib/'crtn.o')
 run('llvm-strip','--strip-unneeded',target)
link_arm(target,objects)
info=subprocess.check_output([str(LLVM/'llvm-readelf.exe'),'-l','-d','-A',str(target)],text=True)
assert '/lib/ld-musl-armhf.so.1' in info and 'libvdecoder.so]' in info
exps=subprocess.check_output([str(LLVM/'llvm-readelf.exe'),'--dyn-syms',str(target)],text=True)
assert any('GLOBAL' in row and 'UND' not in row and 'SemTimedWait' in row for row in exps.splitlines())
inputs=[TLS/'lib/libssl.a',TLS/'lib/libcrypto.a']+[USR/'lib'/n for n in ['libvdecoder.so','libvideoengine.so','libMemAdapter.so']]
meta={'binarySha256':hashlib.sha256(target.read_bytes()).hexdigest(),'bytes':target.stat().st_size,'sources':{p.relative_to(SOURCE).as_posix():hashlib.sha256(p.read_bytes()).hexdigest() for p in SOURCE.rglob('*') if p.suffix in ('.c','.h','.inc','.list')},'sdkInputs':{str(p.relative_to(EXPORTED)):hashlib.sha256(p.read_bytes()).hexdigest() for p in inputs}}
(OUT/'build.json').write_text(json.dumps(meta,indent=2),encoding='utf-8');print(json.dumps({'receiver':str(target),'sha256':meta['binarySha256'],'bytes':meta['bytes']}))


if args.compact_against:
 # Keep the full receiver. A device on a different factory image must use it.
 base=args.compact_against.resolve(strict=True)
 include=OUT/'receiver_delta.h'
 if (SOURCE/include.name).exists():
  raise SystemExit('Remove generated receiver_delta.h from the source directory')
 launcher=OUT/'side-screen.compact'
 if base in {target,launcher,include}:
  raise SystemExit('Factory receiver must be outside the build products')
 subprocess.run([sys.executable,str(SOURCE/'pack_delta.py'),str(base),str(target),str(include)],check=True)
 obj=OUT/'compact_receiver.o'
 run('clang',*flags,'-D_DEFAULT_SOURCE','-fdata-sections','-ffunction-sections','-I',OUT,
     '-c',SOURCE/'compact_receiver.c','-o',obj)
 run('ld.lld','-m','armelf_linux_eabi','--dynamic-linker','/lib/ld-musl-armhf.so.1','--hash-style=both',
     '--gc-sections','-O2','-z','noexecstack','-o',launcher,lib/'crt1.o',lib/'crti.o',lib/'crtbegin.o',obj,
     '-L'+str(lib),'-l:libgcc.a','-L'+str(INPUTS/'https-arm/lib'),'-l:libz.so.1','-l:libc.so',lib/'crtend.o',lib/'crtn.o')
 run('llvm-strip','--strip-unneeded',launcher)
 plan={'factorySha256':hashlib.sha256(base.read_bytes()).hexdigest(),'targetSha256':meta['binarySha256'],
       'launcherSha256':hashlib.sha256(launcher.read_bytes()).hexdigest(),'bytes':launcher.stat().st_size,
       'savingBytes':target.stat().st_size-launcher.stat().st_size}
 (OUT/'compact.json').write_text(json.dumps(plan,indent=2),encoding='utf-8')
 print(json.dumps(plan))

if args.ve_bench:
 bench=OUT/'ve_bench'
 # Exclude panel, scanout, menu and networking paths; keep the same SDK ABI.
 units=[]
 for src in [SOURCE/'video.c',SOURCE/'tests/ve_bench.c']:
  obj=OUT/('bench-'+src.stem+'.o')
  run('clang',*flags,'-DDSC_PHONE_VIDEO','-ffunction-sections','-fdata-sections','-c',src,'-o',obj)
  units.append(obj)
 link_arm(bench,units)
 print(json.dumps({'benchmark':str(bench),'bytes':bench.stat().st_size}))
