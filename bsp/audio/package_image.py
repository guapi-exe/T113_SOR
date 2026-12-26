from pathlib import Path
import hashlib,json,struct,zlib
from dtb_util import properties

OUT=Path(__file__).resolve().parents[2]/'output/t113-audio-20261204'
old=(OUT/'backup'/'side-screen-1008.img').read_bytes()
assert hashlib.sha256(old).hexdigest()=='4e756d82d6d1e509cbcd39e44b898182dde16ffb3e0869af08e245d2afa8dd52'
dtb=(OUT/'native-audio.dtb').read_bytes()
before=properties((OUT/'native-before.dtb').read_bytes());after=properties(dtb)
c='/soc@3000000/codec@2030000';s='/soc@3000000/sound@2030340';d='/soc@3000000/dummy_cpudai@203034c'
u=lambda n:struct.pack('>I',n)
expected={(c,'status'):b'okay\0',(d,'status'):b'okay\0',(s,'status'):b'okay\0',
          (s,'jack_enable'):u(0),(c,'digital_vol'):u(32),(c,'mic3gain'):u(8),
          (c,'pa_level'):u(0),(c,'gpio-spk'):struct.pack('>4I',0x13,3,14,0)}
assert set(after)==set(before)|set(expected)
changed=[]
for key,item in after.items():
    value=item['value']
    if key in expected:assert value==expected[key],key
    else:assert value==before[key]['value'],key
    if key not in before or before[key]['value']!=value:
        changed.append(dict(node=key[0],property=key[1],before=before[key]['value'].hex() if key in before else None,after=value.hex()))
page=struct.unpack_from('<I',old,36)[0];ksize=struct.unpack_from('<I',old,8)[0];rsize=struct.unpack_from('<I',old,16)[0]
assert old[:8]==b'ANDROID!' and page==2048 and rsize==12 and struct.unpack_from('<I',old,24)[0]==0
align=lambda n:(n+page-1)//page*page
zimage=old[page:page+3888208];kernel=zimage+dtb
ramdisk=old[page+align(ksize):page+align(ksize)+rsize]
header=bytearray(old[:page]);struct.pack_into('<I',header,8,len(kernel))
h=hashlib.sha1()
for part in [kernel,ramdisk,b'']:h.update(part);h.update(struct.pack('<I',len(part)))
header[576:596]=h.digest()
image=header+kernel+b'\0'*(align(len(kernel))-len(kernel))+ramdisk+b'\0'*(align(rsize)-rsize)
assert image[page:page+3888208]==zimage
assert len(changed)==8
(OUT/'side-screen-audio.img').write_bytes(image)
meta=dict(size=len(image),sizeHex=f'{len(image):x}',crc32=f'{zlib.crc32(image):08x}',sha256=hashlib.sha256(image).hexdigest(),changes=changed,zimageUnchanged=True,ramdiskUnchanged=True,cpuAndDisplayPropertiesUnchanged=True,compiledKernelUnchanged=True)
(OUT/'image-manifest.json').write_text(json.dumps(meta,indent=2),encoding='utf-8')
env=f'''aud_mount ubifsmount ubi0:UDISK
aud_load ubifsload 45000000 /side-screen/side-screen-audio.img
aud_size itest.l ${{filesize}} == {len(image):x}
aud_crc crc32 45000000 {len(image):x} 42700000
aud_good itest.l *42700000 == {zlib.crc32(image):08x}
aud_close ubifsumount
aud_start echo DSC_AUDIO_TEST; bootm 45000000
aud_select run aud_mount aud_load aud_size aud_crc aud_good aud_close aud_start; ubifsumount; run dsc_select
bootcmd run setargs_nand aud_select
'''
(OUT/'apply-audio.env').write_text(env,encoding='ascii',newline='\n')
(OUT/'rollback-audio.env').write_text('bootcmd run setargs_nand dsc_select\n',encoding='ascii',newline='\n')
print(json.dumps(meta,indent=2))
