"""Build the small independent FunctionFS endpoint owner for Tina, not the video UI."""
import hashlib, os, subprocess, sys
from pathlib import Path
here = Path(__file__).resolve().parent
sdk = here.parents[2]/'.build/home-charcoal/windows-cross-inputs'
lib = sdk/'lib'
llvm = Path(os.environ['LOCALAPPDATA'])/'Android/Sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/windows-x86_64/bin'
out = Path(sys.argv[1]).resolve()
out.mkdir(exist_ok=True, parents=True)
for key in ('TEMP', 'TMP', 'TMPDIR'): os.environ[key] = str(out)
def run(name,*args): subprocess.run([llvm/(name+'.exe'),*args], cwd=out, check=True)
run('clang','--target=arm-linux-musleabihf','-mcpu=cortex-a7','-marm','-fno-pie','-fno-short-enums','-O2','-std=gnu11','-Wall','-Wextra','-Werror','-nostdlibinc','-isystem',sdk/'include','-c',here/'gadget.c','-o','gadget.o')
run('ld.lld','-m','armelf_linux_eabi','--dynamic-linker','/lib/ld-musl-armhf.so.1','--hash-style=both','-z','noexecstack','-o','dsc-bulk',lib/'crt1.o',lib/'crti.o',lib/'crtbegin.o','gadget.o',lib/'libgcc.a','-L'+str(lib),'-l:libc.so',lib/'crtend.o',lib/'crtn.o')
run('llvm-strip','--strip-unneeded','dsc-bulk')
raw = (out/'dsc-bulk').read_bytes()
assert b'libc.so\0' in raw and b':\\\\' not in raw
print(len(raw), hashlib.sha256(raw).hexdigest())
