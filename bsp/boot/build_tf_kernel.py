"""Build the already tested 5.4.61 display kernel with a built-in TF root filesystem."""
from pathlib import Path
import os,shutil,subprocess

sdk=Path(os.environ.get('TINA_SDK', Path.home() / 'T113S3/Tina-Linux'))
base=sdk.parent/'build-cache/ipad4-display/side-screen'
work=base/'tf-standalone';work.mkdir(exist_ok=True)
target=work/'kernel'
if not target.exists():subprocess.run(['cp','-a','--reflink=auto',base/'kernel-appended',target],check=True)
env=dict(os.environ,ARCH='arm',CROSS_COMPILE='arm-openwrt-linux-muslgnueabi-',STAGING_DIR=str(sdk/'out/t113-100ask/staging_dir'))
env['PATH']=str(sdk/'prebuilt/gcc/linux-x86/arm/toolchain-sunxi-musl/toolchain/bin')+':'+env['PATH']
with (work/'kernel-build.log').open('w') as log:
    def run(args):subprocess.run(args,cwd=target,env=env,stdout=log,stderr=subprocess.STDOUT,check=True)
    run(['scripts/config','--file','.config','-e','EXT4_FS','-e','MSDOS_PARTITION','-e','DEVTMPFS','-e','DEVTMPFS_MOUNT',
         '-e','ARM_APPENDED_DTB','-d','ARM_ATAG_DTB_COMPAT'])
    run(['make','olddefconfig'])
    config=(target/'.config').read_text().splitlines()
    for k in ('EXT4_FS','JBD2','MMC','MMC_BLOCK','MMC_SUNXI','MSDOS_PARTITION','DEVTMPFS_MOUNT','ARM_APPENDED_DTB'):
        assert 'CONFIG_'+k+'=y' in config,k
    run(['make','-j5','zImage'])
shutil.copyfile(target/'arch/arm/boot/zImage',work/'zImage')
print('kernel complete', (work/'zImage').stat().st_size, flush=True)
