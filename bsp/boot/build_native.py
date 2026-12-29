"""Build a UDISK-only boot image using the already tested T113-S3 display kernel."""
import difflib
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import zlib


def run(*args, **kwargs):
    return subprocess.run(args, check=True, **kwargs)


base = Path(os.environ.get('DSC_DISPLAY_CACHE', Path.home() / 'T113S3/build-cache/ipad4-display'))
sdk = Path(os.environ.get('TINA_SDK', Path.home() / 'T113S3/Tina-Linux'))
tested = base / 'lvgl-live/optimization'
work = base / 'side-screen'
out = work / 'boot'
kernel = work / 'kernel-appended'
if not kernel.exists():
    run('cp', '-a', '--reflink=auto', tested / 'kernel', kernel)
source = Path('drivers/usb/sunxi_usb/manager/usb_msg_center.c')
original = (tested / 'kernel' / source).read_text()
modified = original.replace('#include <linux/errno.h>', '#include <linux/errno.h>\n#include <linux/err.h>')
host = '\ttypec_set_data_role(port, TYPEC_HOST);\n\ttypec_set_pwr_role(port, TYPEC_SOURCE);\n\ttypec_set_vconn_role(port, TYPEC_SOURCE);'
device = '\ttypec_set_data_role(port, TYPEC_DEVICE);\n\ttypec_set_pwr_role(port, TYPEC_SINK);\n\n\tcfg->port.partner = typec_register_partner(port, &desc);\n\tcfg->port.connected = true;'
for block in (host, device):
    assert modified.count(block) == 1
    content = block.replace('cfg->port.connected = true;', 'cfg->port.connected = !IS_ERR_OR_NULL(cfg->port.partner);')
    indented = '\n'.join('\t' + line if line else '' for line in content.splitlines())
    modified = modified.replace(block, '\tif (!IS_ERR_OR_NULL(port)) {\n' + indented + '\n\t}')
if (kernel / source).read_text() != modified:
    (kernel / source).write_text(modified)
(out / 'sunxi-optional-typec.patch').write_text(''.join(difflib.unified_diff(
    original.splitlines(keepends=True), modified.splitlines(keepends=True),
    'a/' + str(source), 'b/' + str(source))))
cc = sdk / 'prebuilt/gcc/linux-x86/arm/toolchain-sunxi-musl/toolchain/bin'
env = dict(os.environ, PATH=str(cc) + ':' + os.environ['PATH'], ARCH='arm',
           STAGING_DIR=str(sdk / 'out/t113-100ask/staging_dir'),
           CROSS_COMPILE='arm-openwrt-linux-muslgnueabi-')
run(kernel / 'scripts/config', '--file', kernel / '.config', '-e', 'ARM_APPENDED_DTB',
    '-d', 'ARM_ATAG_DTB_COMPAT', cwd=kernel, env=env)
with (out / 'kernel-build.log').open('w') as log:
    run('make', 'olddefconfig', cwd=kernel, env=env, stdout=log, stderr=subprocess.STDOUT)
    config = (kernel / '.config').read_text().splitlines()
    assert 'CONFIG_ARM_APPENDED_DTB=y' in config and 'CONFIG_ARM_ATAG_DTB_COMPAT=y' not in config
    print('Building the native kernel', flush=True)
    run('make', '-j5', 'zImage', cwd=kernel, env=env, stdout=log, stderr=subprocess.STDOUT)

dtb = out / 'native-v1.dtb'
shutil.copyfile(out / 'native-tested.dtb', dtb)
run('fdtput', '-t', 's', dtb, '/', 't113-side-screen', 'native-v1')
props = subprocess.check_output(['fdtget', '-p', dtb, '/chosen'], text=True).splitlines()
for prop in ('linux,initrd-start', 'linux,initrd-end', 'rng-seed', 'kaslr-seed'):
    if prop in props:
        run('fdtput', '-d', dtb, '/chosen', prop)

stock = (tested / 'cpufreq-thermal-boot.img').read_bytes()
assert stock[:8] == b'ANDROID!'
page = struct.unpack_from('<I', stock, 36)[0]
ksize = struct.unpack_from('<I', stock, 8)[0]
rsize = struct.unpack_from('<I', stock, 16)[0]
assert page == 2048 and rsize == 12
def align(length):
    return ((length + page - 1) // page) * page

def android_id(zimage, ramdisk):
    digest = hashlib.sha1()
    for part in (zimage, ramdisk, b''):
        digest.update(part)
        digest.update(struct.pack('<I', len(part)))
    return digest.digest()

ramdisk = stock[page + align(ksize):page + align(ksize) + rsize]
assert android_id(stock[page:page + ksize], ramdisk) == stock[576:596]
zimage = (kernel / 'arch/arm/boot/zImage').read_bytes()
assert struct.unpack_from('<I', zimage, 36)[0] == 0x016f2818
assert len(zimage) % 4 == 0
tree = dtb.read_bytes()
assert struct.unpack_from('>II', tree) == (0xd00dfeed, len(tree))
combined = zimage + tree
header = bytearray(stock[:page])
struct.pack_into('<I', header, 8, len(combined))
header[576:596] = android_id(combined, ramdisk)
blob = bytes(header) + combined.ljust(align(len(combined)), b'\0') + ramdisk.ljust(align(rsize), b'\0')
(out / 'side-screen-v1.img').write_bytes(blob)
manifest = dict(size=len(blob), size_hex=format(len(blob), 'x'), crc32=format(zlib.crc32(blob), '08x'),
                sha256=hashlib.sha256(blob).hexdigest(), zimage_bytes=len(zimage), dtb_bytes=len(tree))
(out / 'native-v1.json').write_text(json.dumps(manifest, indent=2) + '\n')
print(json.dumps(manifest), flush=True)
