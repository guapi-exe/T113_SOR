from pathlib import Path
import os,sys
if not __debug__:raise RuntimeError('Validation requires Python without -O')
root=Path(__file__).resolve().parents[3]
suffix=os.environ.get('DSC_FACTORY_SUFFIX','')
assert not suffix or (suffix.isascii() and suffix.isalnum() and len(suffix)<=24)
if '--no-rgb565-dither' in sys.argv and '--rgb565-dither' in sys.argv:
    raise ValueError('Conflicting RGB565 frame modulation flags')
# Keep timing experiments out of release builds and use the exact FRM
# setting tested with the 2195-pixel timing on the original DSC panel.
panel60 = '--panel60-lab' in sys.argv
if panel60 and (not suffix or '--no-rgb565-dither' not in sys.argv):
    raise ValueError('Panel lab builds require DSC_FACTORY_SUFFIX and --no-rgb565-dither')
here=root/'tmp'/('dsc-factory-build'+('-'+suffix if suffix else ''))
here.mkdir(parents=True,exist_ok=True)
for name in ('TEMP','TMP','TMPDIR'):
 os.environ[name]=str(here)
sys.dont_write_bytecode=True
from pathlib import Path
import subprocess, os, tarfile, shutil, hashlib
import struct
workspace=root
root=workspace/'t113-desk'
work=root/'.build/home-charcoal'
sdk=work/'windows-cross-inputs'
bin=Path(os.environ['LOCALAPPDATA'])/'Android/Sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/windows-x86_64/bin'
assert (sdk/'ready').is_file()
def run(exe,*args):
 subprocess.run([str(bin/(exe+'.exe')),*map(str,args)],check=True)
obj=sdk/'objects'
stage=here/'include'
shutil.copytree(root/'device/include',stage,dirs_exist_ok=True)
header=stage/'desk.h'
old=header.read_bytes()
assert old.count(b'#define DESK_VERSION "0.9.2-preview.1"')==1

from protection import configuration, identity
import json
config=configuration()
if config['protected']:
 if not suffix: raise ValueError('Use a unique DSC_FACTORY_SUFFIX for protected builds')
 header.write_bytes(old.replace(b'#define DESK_VERSION "0.9.2-preview.1"',f'#define DESK_VERSION "{config["version"]}"'.encode()))
inc=[stage,'.build/https-arm/include','vendor/lvgl','vendor/whale-on-desk','vendor/t113-uapi','vendor/lua/src','vendor/cjson','vendor/libvterm/include']
flags=['--target=arm-linux-musleabihf','-mcpu=cortex-a7','-mfpu=neon-vfpv4','-mfloat-abi=hard','-marm','-fno-short-enums','-fno-pie','-O3','-DNDEBUG','-std=gnu99','-DDESK_WITH_G2D=1','-DDESK_WITH_CURL=1','-DDESK_WITH_ALSA=1','-DLV_CONF_INCLUDE_SIMPLE','-DLV_USE_FREETYPE=1','-DCJSON_HIDE_SYMBOLS','-DCJSON_NESTING_LIMIT=32','-D_DEFAULT_SOURCE','-D_CRT_SECURE_NO_WARNINGS','-nostdlibinc','-isystem',sdk/'include','-isystem',sdk/'freetype2']
for p in inc:flags+=['-I',root/p]
work=here/'arm';work.mkdir(exist_ok=True,parents=True)
flags+=['-fdata-sections','-ffunction-sections']
receiver=root/'tools/streaming/receiver'
cedar=here/'receiver'
cedar_usr=root/'.build/receiver-sdk/Tina-Linux/out/t113-100ask/staging_dir/target/usr'
flags+=['-DDSC_PHONE_VIDEO=1','-I',receiver]
lib=sdk/'lib';target=work/'dsc-splash'
flags+=['-I',root/'tools/streaming/receiver']
run('clang',*flags,'-DDSC_SPLASH_ONLY=1','-Os','-mthumb','-c',root/'tools/streaming/receiver/native_scanout.c','-o',work/'boot_screen.o')
legacy_frm = '--legacy-rgb565-splash' in sys.argv
if legacy_frm and ('--splash' not in sys.argv or '--no-rgb565-dither' in sys.argv):
    raise ValueError('Legacy RGB565 compatibility is for a standalone splash update only')
run('clang',*flags,*(['-DDSC_LEGACY_RGB565_SPLASH'] if legacy_frm else []),'-Wall','-Wextra','-Werror','-Os','-mthumb','-c',root/'device/src/boot_splash.c','-o',work/'boot.o')
run('ld.lld','-m','armelf_linux_eabi','--dynamic-linker','/lib/ld-musl-armhf.so.1','--hash-style=both','--build-id=sha1','--gc-sections','-z','noexecstack','-o',target,lib/'crt1.o',lib/'crti.o',lib/'crtbegin.o',work/'boot.o',work/'boot_screen.o',lib/'libgcc.a','--as-needed','-L'+str(lib),'-l:libgcc_s.so.1','-l:libc.so',lib/'crtend.o',lib/'crtn.o')
run('llvm-strip','--strip-unneeded',target)
print(target.name,target.stat().st_size,hashlib.sha256(target.read_bytes()).hexdigest())
if '--splash' in sys.argv:sys.exit(0)
# The DSC panel packs RGB565. Enable its controller's frame modulation in
# both the boot logo and the Linux device tree, including after DSI recovery.
# The first tile is identical to the Linux splash. build.py validates its
# digest, the audio kernel and the expected memory layout before linking.
subprocess.run([sys.executable,'-B',root/'device/boot/build.py',here.parent/'dsc-package-1216/base/mnt/UDISK/side-screen/side-screen-audio.img',here.parent/'dsc-boot-1214/marks.bin',here/'logo','--llvm',bin,
                *(['--panel60-lab'] if panel60 else []),
                *(['--usb1-host'] if '--usb1-host' in sys.argv else []),
                *([] if '--no-rgb565-dither' in sys.argv else ['--rgb565-dither'])],check=True)
if '--logo' in sys.argv:sys.exit(0)
# Always compile the receiver from this checkout. The verified archive supplies
# legacy resources, but its side-screen predates the separate cursor plane.
subprocess.run([sys.executable,'-B',receiver/'build_windows.py','--out',cedar],check=True)
shutil.copyfile(cedar/'side-screen',work/'side-screen')
# All modules using Desk must share its current ABI, including companion and agent.
import re
cmake=(root/'device/CMakeLists.txt').read_text(encoding='utf8')
core_names=[]
for line in cmake.splitlines():
 if re.match(r'\s*(?:add_library|target_sources)\(desk_core\s',line):
  core_names.extend(re.findall(r'src/(\w+)\.c\b',line))
assert {'runtime','home','companion','agent','native_g2d','printers','links',
        'battery','battery_control','battery_guard'} <= set(core_names)
assert len(core_names)==len(set(core_names))
crypto_objects=[];crypto_libs=[]
if config['protected']:
 # The same system library is verified again during rootfs assembly.
 source=here.parent/'dsc-image-1216/original.tar'
 assert hashlib.sha256(source.read_bytes()).hexdigest()=='78b0fee7ce1ab6c175dd9dcb0821260786995c43faa7722f51ba5a8ab0c6ebbd'
 with tarfile.open(source) as ar:
  crypto=(work/'libcrypto.so.1.1');crypto.write_bytes(ar.extractfile('usr/lib/libcrypto.so.1.1').read())
 # Tina's pre-stripped DSO has two STB_LOCAL sentinels past sh_info. LLD
 # rejects them. Repair only those two entries in this link-time copy; the
 # shipping DSO stays byte-for-byte identical to the verified base image.
 from elftools.elf.elffile import ELFFile
 import io
 blob=bytearray(crypto.read_bytes());elf=ELFFile(io.BytesIO(blob));assert elf.elfclass==32
 syms=elf.get_section_by_name('.dynsym')
 for i,sym in enumerate(syms.iter_symbols()):
  if i>=syms['sh_info'] and sym['st_info']['bind']=='STB_LOCAL':
   assert sym.name in ('_init','_fini')
   blob[syms['sh_offset']+i*syms['sh_entsize']+12]|=0x10
 crypto.write_bytes(blob)
 crypto_libs.append(crypto)
 headers=root/'.build/receiver-sdk/build-cache/ipad4-display/side-screen/third_party/tls/include'
 mono=root/'vendor/monocypher/src'
 flags+=['-I',headers,'-I',mono,'-DDSC_EMBEDDED_ED25519=1','-DDSC_PROTECTED_CORE=1','-DDSC_STABLE_OTA=1',
         '-DDSC_RELEASE_PUBLIC_KEY_HEX="'+config['vendorPublicKey']+'"']
 for src in [mono/'monocypher.c',mono/'optional/monocypher-ed25519.c']:
  dest=work/(src.stem+'.o');run('clang',*flags,'-mthumb','-Os','-c',src,'-o',dest);crypto_objects.append(dest)
 core_names.append('sealed_core')
for name in (*core_names,'main','http','update_helper'):
 cold=name in ('tv_cast','management','http','printers','printer_editor','clock_sounds','clock_service','firmware_device','model','orientation','main','notes','update_helper','screen_terminal')
 tv_sdk=['-DDSC_TV_CEDARC','-I',cedar_usr/'include','-I',cedar_usr/'include/allwinner/include'] if name=='tv_cast' else []
 run('clang',*flags,*tv_sdk,*(['-mthumb','-Oz'] if cold else (['-mthumb','-Os'] if name in ('runtime','platform','home','providers') else [])),'-c',root/('device/src/'+name+'.c'),'-o',work/(name+'.c.o'))
lib=sdk/'lib'
assets=work/'whale_assets.c.o'
run('clang',*flags,'-c',root/'vendor/whale-on-desk/whale_assets.c','-o',assets)
vterm_objects=[]
for source in sorted((root/'vendor/libvterm/src').glob('*.c')):
 target=work/('vterm-'+source.name+'.o')
 run('clang',*flags,'-c',source,'-o',target)
 vterm_objects.append(target)
run('clang',*flags,'-I',cedar_usr/'include','-I',cedar_usr/'include/allwinner/include','-c',receiver/'video.c','-o',work/'phone_video.o')
archive=work/'libdesk_core.new.a'
assert not archive.exists(), 'Previous core archive was not finalized'
objects=[work/(name+'.c.o') for name in core_names]+[assets,work/'phone_video.o',*vterm_objects]
run('llvm-ar','rcs',archive,*objects)
assert subprocess.check_output([bin/'llvm-ar.exe','t',archive],text=True).splitlines()==[p.name for p in objects]
archive.replace(work/'libdesk_core.a')
release=workspace/'output/dsc-board-20261204/lib'
linklibs=sdk/'link-libs';linklibs.mkdir(exist_ok=True)
xz=root/'vendor/xz-embedded';restore=[]
for f in [root/'device/src/storage_restore.c',xz/'xz_crc32.c',xz/'xz_dec_lzma2.c',xz/'xz_dec_stream.c']:
 out=work/(f.stem+'.o');run('clang',*flags,'-Oz','-mthumb','-I',xz,'-DXZ_DEC_DYNALLOC','-c',f,'-o',out);restore.append(out)
artifacts=[]
for exe,main in [('t113-desk',[work/'main.c.o',work/'http.c.o']),
                 ('dsc-update-helper',[work/'update_helper.c.o',work/'firmware_device.c.o'])]:
 target=work/exe
 run('ld.lld','-m','armelf_linux_eabi','--dynamic-linker','/lib/ld-musl-armhf.so.1','--hash-style=both','--gc-sections','-O2','--build-id=sha1','--eh-frame-hdr','-z','noexecstack','-o',target,lib/'crt1.o',lib/'crti.o',lib/'crtbegin.o',*main,*crypto_objects,'--dynamic-list='+str(receiver/'cedar-exports.list'),*(['--export-dynamic-symbol=InitializeVideoDecoder','--export-dynamic-symbol=GetConfigParamterInt'] if exe=='t113-desk' else []),'--start-group',work/'libdesk_core.a',*[obj/('libdesk_'+x+'.a') for x in ('json','lua')],sdk/'libdesk_lvgl.a',lib/'libgcc.a','--end-group','--allow-shlib-undefined','--as-needed','-L'+str(linklibs),'-L'+str(release),'-L'+str(lib),'-L'+str(cedar),*crypto_libs,'-l:libvdecoder.so','-l:libvideoengine.so','-l:libMemAdapter.so','-l:libfreetype.so.6','-l:libcurl.so.4','-l:libz.so.1','-l:libasound.so.2','-l:libgcc_s.so.1','-l:libc.so',lib/'crtend.o',lib/'crtn.o')
 run('llvm-strip','--strip-unneeded',target)
 info=subprocess.check_output([str(bin/'llvm-readelf.exe'),'-l','-d','-A',str(target)],text=True)
 assert '/lib/ld-musl-armhf.so.1' in info and 'libc.so]' in info and 'armeabi-v7a' not in info
 print(exe,[(line.split('[')[-1].strip(']')) for line in info.splitlines() if '(NEEDED)' in line])
 artifacts.append((exe,target,hashlib.sha256(target.read_bytes()).hexdigest()))
 print(exe,target.stat().st_size,artifacts[-1][2])

# Build the isolated SSH reader and both module and Go license notices before marking the build complete.
subprocess.run([sys.executable,'-B',root/'device/ssh-monitor/build.py',work/'dsc-ssh'],check=True)
(here/'core-build.json').write_text(json.dumps(identity(here,config),indent=2)+'\n',encoding='utf8')
