"""Build the fixed SD boot area from the panel kernel and the tested board loader."""
import binascii
import hashlib
import json
import shutil
import struct
import subprocess
from pathlib import Path
from tf_oscillator import configure

work = Path(__file__).resolve().parent
original = work.parent / 'sd-recovery-build'
tree = work / 'panel-tf.dtb'
shutil.copyfile(work.parent / 'boot/native-v1.dtb', tree)
def run(*args, **options):
    return subprocess.run(list(map(str, args)), check=True, **options)
def get(node, prop):
    return run('fdtget', tree, node, prop, capture_output=True, text=True).stdout.strip()
mmc = get('/aliases', 'mmc0')
wifi = '/soc@3000000/sdmmc@4021000'
if get(mmc, 'status') != 'okay' or get(wifi, 'status') != 'okay':
    raise ValueError('SD or Wi-Fi host disabled in original board DTB')
args = ('root=PARTUUID=5313a604-01 rootfstype=ext4 rootwait rw rootflags=noatime,errors=remount-ro '
        'init=/tf-init console=ttyS3,115200 earlyprintk=sunxi-uart,0x02500C00 clk_ignore_unused '
        'cma=20M loglevel=7 androidboot.hardware=sun8iw20p1 androidboot.dramsize=128 '
        'boot_type=1 androidboot.boot_type=1 androidboot.serialno=20080411')
run('fdtput', '-t', 's', tree, '/chosen', 'bootargs', args)
for prop in ('cd-gpios', 'cd-used-24M'):
    run('fdtput', '-d', tree, mmc, prop)
run('fdtput', tree, mmc, 'non-removable')
spi = '/soc@3000000/spi@4025000'
for node in (spi + '/spi-nand@0', spi):
    run('fdtput', '-t', 's', tree, node, 'status', 'disabled')
assert get('/chosen', 'bootargs') == args and get(wifi, 'status') == 'okay'
kernel = (work / 'zImage').read_bytes() + tree.read_bytes()
assert kernel[36:40] == bytes.fromhex('18286f01') and len(kernel) < (16384 - 512) * 512
(work / 'panel-kernel').write_bytes(kernel)
dest = work / 'loader-src'
if not dest.exists():
    run('cp', '-a', '--reflink=auto', original, dest)
shutil.copyfile(work / 'tf_boot.c', dest / 'card_recovery.c')
configure(original, dest)
assert any(line.split()[:3] == ['#define', 'CONFIG_CPU_FREQ', '600000000']
           for line in (dest / 'board.h').read_text().splitlines())
blobs = [('KERNEL', kernel, 512), ('TREE', tree.read_bytes(), 16384)]
(dest / 'recovery_extents.h').write_text(''.join(
    f'#define {name}_BYTES {len(data)}u\n#define {name}_LBA {lba}u\n#define {name}_CRC 0x{binascii.crc32(data):08x}u\n'
    for name, data, lba in blobs))
ccdir = Path('/home/guapi/Desktop/rv1126/rv1126b_linux6.1/prebuilts/gcc/linux-x86/arm')
prefix, = ccdir.glob('*/bin/arm-none-linux-gnueabihf-gcc')
run('make', '-j4', 'VARIANT=sdmmc', 'CROSS_COMPILE=' + str(prefix)[:-4], 'build-sdmmc/awboot-boot.bin', cwd=dest)
boot = work / 'tf-boot0.bin'
shutil.copyfile(dest / 'build-sdmmc/awboot-boot.bin', boot)
run('cc', dest / 'tools/mksunxi.c', '-o', work / 'mksunxi')
run(work / 'mksunxi', boot, '512')
image = bytearray(boot.read_bytes())
assert image[4:12] == b'eGON.BT0' and len(image) == struct.unpack_from('<I', image, 16)[0] < 65536
orig, = struct.unpack_from('<I', image, 12)
struct.pack_into('<I', image, 12, 0x5f0a6c39)
assert sum(struct.unpack(f'<{len(image)//4}I', image)) & 0xffffffff == orig
print(json.dumps({'root': args, 'boot0': len(image), 'kernel': len(kernel), 'tree': len(tree.read_bytes()),
                  'kernel_sha256': hashlib.sha256(kernel).hexdigest()}))
