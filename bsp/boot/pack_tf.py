"""Package every allocated ext4 block and the raw boot area. No mounted disk needed."""
import gzip
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess

work = Path(__file__).resolve().parent
total = 31266439168
offset = 16 * 1024**2
bs = 4096
image = work/'root.ext4'
assert offset + image.stat().st_size == total
env = dict(os.environ, LC_ALL='C')
def run(*args):
    return subprocess.run(list(map(str,args)),check=True,text=True,capture_output=True,env=env).stdout
def debug(command):
    return run('debugfs','-R',command,image)
def ranges():
    info = run('dumpe2fs',image)
    count = int(re.search(r'^Block count:\s+(\d+)',info,re.M)[1])
    free = int(re.search(r'^Free blocks:\s+(\d+)',info,re.M)[1])
    assert int(re.search(r'^Block size:\s+(\d+)',info,re.M)[1]) == bs and count*bs == image.stat().st_size
    areas = []
    end = 0
    for group in re.split(r'(?=^Group \d+:)',info,flags=re.M)[1:]:
        low, high = map(int,re.match(r'Group \d+: \(Blocks (\d+)-(\d+)\)',group).groups())
        assert low == end
        cursor = low
        free_line = re.search(r'^  Free blocks:[ \t]*(.*)$',group,re.M)[1].strip()
        for item in (free_line.split(', ') if free_line else []):
            limits = list(map(int,item.split('-')))
            a,b = limits[0],limits[-1]
            assert cursor <= a <= b <= high
            if a > cursor:
                areas.append((cursor,a))
            cursor = b + 1
        end = high + 1
        if cursor < end:
            areas.append((cursor,end))
    assert end == count and sum(b-a for a,b in areas)==count-free
    return [(a*bs+offset,b*bs+offset) for a,b in areas], count-free

def aggregate(areas):
    result = []
    for a,b in sorted(areas):
        if result and a <= result[-1][1]:
            result[-1][1] = max(b,result[-1][1])
        else:
            result.append([a,b])
    return result

mbr = bytearray(offset)
struct.pack_into('<I',mbr,440,0x5313a604)
struct.pack_into('<B3sB3sII',mbr,446,0,b'\xfe\xff\xff',0x83,b'\xfe\xff\xff',offset//512,(total-offset)//512)
mbr[510:512] = b'\x55\xaa'
segments = [('tf-boot0.bin',16),('panel-kernel',512),('panel-tf.dtb',16384)]
parts = {}
for name,lba in segments:
    blob = (work/name).read_bytes()
    assert lba*512+len(blob) < offset
    mbr[lba*512:lba*512+len(blob)] = blob
    parts[name] = {'lba':lba,'bytes':len(blob),'sha256':hashlib.sha256(blob).hexdigest()}
areas,used = ranges()
# Overwrite the final sectors too, to clear a stale secondary partition table.
areas = aggregate([(0,offset),*areas,(total-1024**2,total)])
app = '/data/side-storage/side-screen/side-screen'
app_sha = hashlib.sha256((work.parent/'board/side-screen').read_bytes()).hexdigest()
for path,mode in [('/tf-init','0755'),(app,'0755'),('/etc/init.d/t113-side-screen','0755'),
                  ('/data/side-storage/wifi/wpa_supplicant.conf','0600'),('/data/side-storage/side-screen/board.key','0600')]:
    record=debug('stat '+path)
    assert re.search(r'Mode:\s+0?'+mode.lstrip('0')+r'\s',record) and re.search(r'User:\s+0\s+Group:\s+0',record),path
assert 'Type: character special' in debug('stat /dev/console')
verify_app = work/'app-extracted'
subprocess.run(['debugfs','-R',f'dump {app} {verify_app}',str(image)],check=True,capture_output=True)
assert hashlib.sha256(verify_app.read_bytes()).hexdigest()==app_sha
assert 'boot' in debug('cat /etc/inittab') and debug('cat /etc/init.d/load_script.conf')=='adbd\nt113-side-screen\n'
root = work/'root'
shell = ['qemu-arm-static','-L',str(root),str(root/'bin/busybox'),'sh','-n']
for path in ('tf-init','etc/init.d/rcS','usr/bin/hotplug.sh','etc/init.d/t113-side-screen','data/side-storage/side-screen/start-panel.sh'):
    run(*shell,root/path)
for name in ('libawh264.so','libvdecoder.so','libvideoengine.so','libMemAdapter.so'):
    assert 'Inode:' in debug('stat /usr/lib/'+name)
for name in ('aic8800_bsp.ko','aic8800_fdrv.ko'):
    assert 'Inode:' in debug('stat /lib/modules/5.4.61/'+name)
bootargs = run('fdtget',work/'panel-tf.dtb','/chosen','bootargs').strip()
assert 'root=PARTUUID=5313a604-01' in bootargs and 'ubi' not in bootargs
assert run('fdtget',work/'panel-tf.dtb','/soc@3000000/spi@4025000','status').strip()=='disabled'
assert run('fdtget',work/'panel-tf.dtb','/soc@3000000/sdmmc@4021000','status').strip()=='okay'
manifest = {'version':1,'card_bytes':total,'sector_bytes':512,'partuuid':'5313a604-01','ext4_offset':offset,
            'ext4_used_blocks':used,'block_bytes':bs,'bootargs':bootargs,'boot':parts,'app_sha256':app_sha,
            'write_bytes':sum(b-a for a,b in areas),'ranges':[]}
with image.open('rb') as disk, gzip.open(work/'tf-blocks.gz','wb',compresslevel=1) as packed:
    for a,b in areas:
        h = hashlib.sha256()
        pos = a
        while pos < b:
            if pos < offset:
                data = mbr[pos:min(offset,b)]
            else:
                disk.seek(pos-offset)
                data = disk.read(min(2**20,b-pos))
            assert data
            packed.write(data); h.update(data); pos += len(data)
        manifest['ranges'].append({'offset':a,'length':b-a,'sha256':h.hexdigest()})
print('Boot area and allocated ext4 blocks packed',len(areas),manifest['write_bytes'],flush=True)
whole = hashlib.sha256(mbr)
with image.open('rb') as disk:
    while block := disk.read(8*1024**2):
        whole.update(block)
manifest['image_sha256']=whole.hexdigest()
(work/'tf-manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
print('Full logical disk SHA256',whole.hexdigest(),flush=True)
