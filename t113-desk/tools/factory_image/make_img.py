from image import *
if (here/'unpacked').exists():raise SystemExit('Use a fresh tmp/dsc-factory-build directory; previous readback still exists.')
build()
make()
subprocess.run([here.parent/'dsc-image-1216/openixcli.exe','unpack',image,'-o',here/'unpacked'],cwd=here,check=True,stdout=subprocess.DEVNULL)
subprocess.run([sys.executable,'-B',Path(__file__).with_name('validate.py')],cwd=here,check=True)
