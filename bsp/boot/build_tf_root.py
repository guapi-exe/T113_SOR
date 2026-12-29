"""Run under fakeroot in the private build directory. Make a full-card ext4 root."""
from pathlib import Path
import os
import re
import shutil
import stat
import subprocess

work = Path(__file__).resolve().parent
sdk = Path(os.environ.get('TINA_SDK', Path.home() / 'T113S3/Tina-Linux'))
stock = sdk / 'out/t113-100ask/rootfs.img'
tree = work / 'root'
image = work / 'root.ext4'
root_bytes = (31266439168 - 16 * 1024**2) // 4096 * 4096
os.umask(0o077)
def run(*args):
    subprocess.run(list(map(str, args)), check=True, cwd=work)
def install(source, rel, mode):
    dest = tree / rel
    if dest.is_symlink():
        dest.unlink()
    shutil.copyfile(source, dest)
    dest.chmod(mode)
    os.chown(dest, 0, 0)
def write(rel, content, mode=0o644):
    dest = tree / rel
    assert not dest.is_symlink()
    dest.write_text(content)
    dest.chmod(mode)
    os.chown(dest, 0, 0)

# Unpack on each build, in the same fakeroot session as mke2fs.
# Reusing the real tree would lose fakeroot's device and ownership records.
if tree.exists():
    assert tree.parent == work and tree.name == 'root' and not tree.is_symlink()
    shutil.rmtree(tree)
run('unsquashfs', '-no-progress', '-d', tree, stock)
for rel in ['proc', 'sys', 'dev', 'tmp', 'run', 'mnt/UDISK', 'data', 'data/side-storage',
            'data/side-storage/side-screen', 'data/side-storage/wifi']:
    d = tree / rel
    assert not d.is_symlink()
    d.mkdir(exist_ok=True)
    os.chown(d, 0, 0)
    d.chmod(0o700 if rel.startswith('data/side-storage/') else (0o1777 if rel == 'tmp' else 0o755))
for name, typ, major, minor in [('console', stat.S_IFCHR, 5, 1), ('null', stat.S_IFCHR, 1, 3)]:
    dev = tree / 'dev' / name
    if not dev.exists():
        os.mknod(dev, typ | 0o600, os.makedev(major, minor))
    assert stat.S_ISCHR(dev.stat().st_mode)
    os.chown(dev, 0, 0)
install(work / 'tf-init', 'tf-init', 0o755)
write('etc/inittab', '::sysinit:/etc/init.d/rcS boot\n::respawn:-/bin/sh\n::shutdown:/bin/sync\n::shutdown:/bin/umount -a -r\n')
rc = (tree / 'etc/init.d/rcS').read_text()
# Remove the NAND-only automounter, which reformats partitions after mount errors.
rc = rc[:rc.index('#mkfs_jffs2')] + rc[rc.index('rc_preboot()'):]
rc = rc[:rc.index('rc_mount_filesystem()')] + 'rc_mount()\n{\n' + rc[rc.index('\t# enable hotplug'):]
rc = rc[:rc.index('rc_ota()')] + rc[rc.index('rc_final()'):]
rc = rc[:rc.index('#the ota should be last')]
assert 'mkfs' not in rc and '/dev/by-name' not in rc
write('etc/init.d/rcS', rc, 0o755)
hotplug = 'usr/bin/hotplug.sh'
vendor = (tree / hotplug).read_text()
header, rest = vendor.split('\n', 1)
guard = """# SDC0 supplies the running system; hotplug must never fsck or unmount it.
case "$MDEV" in
    mmcblk*)
        rootdev=$(awk '$5 == "/" {print $3; exit}' /proc/self/mountinfo)
        syspath=$(readlink -f "/sys/dev/block/$rootdev")
        if [ -n "$syspath" ]; then
            rootpart=${syspath##*/}
            [ "$MDEV" != "$rootpart" ] && [ "$MDEV" != "${rootpart%p[0-9]*}" ] || exit 0
        fi
        ;;
esac
"""
write(hotplug, header+'\n'+guard+rest, 0o755)
mods = (tree / 'etc/init.d/rc.modules').read_text()
mods = mods[:mods.index('export boot_partition=')] + mods[mods.index('# U11'):]
write('etc/init.d/rc.modules', mods, 0o755)
write('etc/init.d/rc.final', '#!/bin/sh\namixer cset name="Headphone Switch" 1\n', 0o755)
install(work / 'S98side-screen', 'etc/init.d/t113-side-screen', 0o755)
write('etc/init.d/load_script.conf', 'adbd\nt113-side-screen\n')
base = 'data/side-storage/side-screen/'
install(work.parent/'board/side-screen', base+'side-screen', 0o755)
install(work / 'lvgl-bridge', base+'lvgl-bridge', 0o755)
install(work / 'start-panel.sh', base+'start-panel.sh', 0o755)
for name in ('ca.pem', 'board.crt', 'board.key', 'peer.sha256'):
    install(work / '.private' / name, base+name, 0o600)
install(work / '.private/wpa_supplicant.conf', 'data/side-storage/wifi/wpa_supplicant.conf', 0o600)
write(base+'settings', '1 100 0 2 2 1 1\n', 0o600)
write('etc/t113-tf-release', 'T113-S3 TF standalone v1\n')
for name in ['lib/modules/5.4.61/aic8800_bsp.ko', 'lib/modules/5.4.61/aic8800_fdrv.ko',
             'usr/sbin/aic-wlan-start', 'etc/init.d/adbd', 'bin/busybox', 'lib/ld-musl-armhf.so.1']:
    assert os.path.lexists(tree / name), name
if image.exists():
    assert image.is_file() and not image.is_symlink()
    image.unlink()
with image.open('xb') as stream:
    stream.truncate(root_bytes)
run('mke2fs', '-q', '-F', '-t', 'ext4', '-b', '4096', '-i', '131072', '-m', '0',
    '-L', 'T113-TFROOT', '-U', '5313a604-0ab0-4fea-b113-000000000001',
    '-O', '^metadata_csum_seed', '-E', 'nodiscard,lazy_itable_init=0,lazy_journal_init=0',
    '-d', tree, image)
run('e2fsck', '-fn', image)
print('Full ext4 root verified', root_bytes, flush=True)
